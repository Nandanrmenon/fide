#include "runcontroller.h"

#include "debugger.h"
#include "icons.h"
#include "languages.h"
#include "managedservers.h"
#include "settings.h"
#include "shortcuts.h"
#include "tools.h"

#include <QAction>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QProcess>
#include <QRegularExpression>
#include <QToolBar>

namespace {

QStringList lines(const QJsonValue &value)
{
    return value.isString() ? QStringList{value.toString()} : QVariant(value.toArray().toVariantList()).toStringList();
}

} // namespace

RunController::RunController(Debugger *debugger, QWidget *window)
    : QObject(window), m_window(window), m_debugger(debugger), m_toolBar(new QToolBar(tr("Run"), window)), m_targets(new QComboBox),
      m_deviceList(new QComboBox)
{
    const auto action = [&](const char *id, Icons::Shape shape, auto slot) {
        QAction *a = Shortcuts::action(QString::fromLatin1(id), this);
        a->setIcon(Icons::get(shape));
        const auto showKeys = [a] {
            const QString keys = a->shortcut().toString(QKeySequence::NativeText);
            a->setToolTip(keys.isEmpty() ? a->text() : QStringLiteral("%1 (%2)").arg(a->text(), keys));
        };
        showKeys();
        connect(a, &QAction::changed, a, showKeys);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    m_runAction = action("run.run", Icons::Play, [this] { run(); });
    m_debugAction = action("debug.start", Icons::Bug, [this] { debug(); });
    m_testAction = Shortcuts::action(QStringLiteral("run.test"), this);
    connect(m_testAction, &QAction::triggered, this, &RunController::testRequested);
    m_stopAction = action("run.stop", Icons::Stop, [this] { stop(); });
    m_reloadAction = action("run.reload", Icons::Bolt, [this] { sendControl(QStringLiteral("reload")); });
    m_restartAction = action("run.restart", Icons::Restart, [this] { sendControl(QStringLiteral("restart")); });
    m_cancelAction = new QAction(tr("Cancel Running Task"), this);
    connect(m_cancelAction, &QAction::triggered, this, [this] { m_task.stop(); });

    for (QComboBox *box : {m_targets, m_deviceList})
        box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_targets->setToolTip(tr("What to run"));
    m_deviceList->setToolTip(tr("Device"));

    m_toolBar->setObjectName(QStringLiteral("runToolBar"));
    m_toolBar->setMovable(false);
    m_toolBar->addWidget(m_targets);
    m_deviceItem = m_toolBar->addWidget(m_deviceList);
    m_toolBar->addActions({m_runAction, m_debugAction, m_stopAction, m_reloadAction, m_restartAction});

    connect(m_targets, &QComboBox::currentIndexChanged, this, &RunController::targetChanged);
    connect(&m_devices, &Devices::changed, this, &RunController::showDevices);

    connect(&m_app, &ProcessRunner::output, this, [this](const QString &text) {
        emit consoleOutput(text);
        if (const QString ready = m_controls[u"ready"].toString(); !ready.isEmpty() && !m_reloadReady) {
            m_recentOutput = (m_recentOutput + text).right(2000); // the line may arrive in pieces
            if (m_recentOutput.contains(ready)) {
                m_reloadReady = true;
                updateActions();
            }
        }
    });
    connect(&m_app, &ProcessRunner::finished, this, [this](int code, bool stopped) {
        emit consoleOutput(stopped ? tr("\nStopped.\n") : tr("\nFinished with exit code %1.\n").arg(code));
        m_controls = {};
        m_reloadReady = false;
        updateActions();
        emit runningChanged(false);
    });
    connect(m_debugger, &Debugger::output, this, &RunController::consoleOutput);
    connect(m_debugger, &Debugger::stateChanged, this, [this, active = false]() mutable {
        if (!m_debugger->isActive()) {
            m_controls = {};
            m_reloadReady = false;
        }
        updateActions();
        if (std::exchange(active, m_debugger->isActive()) != m_debugger->isActive())
            emit runningChanged(m_debugger->isActive());
    });
    connect(m_debugger, &Debugger::adapterEvent, this, [this](const QString &name) {
        if (m_debugger->isActive() && name == m_controls[u"ready"].toString()) {
            m_reloadReady = true;
            updateActions();
        }
    });
    connect(&m_task, &ProcessRunner::output, this, &RunController::taskOutput);
    connect(&m_task, &ProcessRunner::finished, this, [this](int code, bool stopped) {
        emit taskOutput(stopped ? tr("%1 was cancelled.\n").arg(m_taskName)
                        : code == 0 ? tr("✓ %1 finished.\n").arg(m_taskName)
                                    : tr("✗ %1 failed (exit code %2).\n").arg(m_taskName).arg(code));
        updateActions();
        const Done done = std::exchange(m_taskDone, {});
        emit taskFinished();
        if (done)
            done(code == 0 && !stopped);
    });

    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(150);
    connect(&m_reloadTimer, &QTimer::timeout, this, [this] { sendControl(QStringLiteral("reload")); });
    m_emulatorTimer.setInterval(4000);
    connect(&m_emulatorTimer, &QTimer::timeout, &m_devices, &Devices::refresh);
    updateActions();
}

// ---- Menu and toolbar ----

void RunController::fillMenu(QMenu *menu)
{
    m_menu = menu;
    fillProjectMenu();
}

void RunController::fillProjectMenu()
{
    if (!m_menu)
        return;
    m_menu->clear();
    m_menu->addActions({m_runAction, m_testAction, m_stopAction, m_reloadAction, m_restartAction});
    QString group;
    for (const Command &command : std::as_const(m_project.tasks)) {
        if (command.group != group) {
            group = command.group;
            m_menu->addSection(group);
        }
        QString label = command.name;
        QAction *action = m_menu->addAction(label.replace(u'&', QStringLiteral("&&")), this,
                                            [this, command] { promptTask(command); });
        action->setStatusTip(command.text());
        action->setEnabled(!m_task.isRunning());
        action->setData(true); // a task
    }
    m_menu->addSeparator();
    if (!m_devices.source().isEmpty())
        m_menu->addAction(tr("Refresh Devices"), &m_devices, &Devices::refresh);
    if (!m_project.root.isEmpty()) {
        m_menu->addAction(tr("Run a Command…"), this, &RunController::promptCommand);
        m_menu->addAction(tr("Edit Project Commands"), this, &RunController::editCommandsRequested);
    }
    m_menu->addAction(m_cancelAction);
}

const Command *RunController::target() const
{
    const int index = m_targets->count() ? m_targets->currentData().toInt() : kCurrentFile;
    return index >= 0 && index < m_project.runs.size() ? &m_project.runs[index] : nullptr;
}

void RunController::setProject(const Project &project)
{
    // Without run commands "Current File" was not a choice, so commands from a new plugin replace it.
    const bool keepTarget = project.root == m_project.root && !m_project.runs.isEmpty();
    const QString selected = m_targets->currentText();
    m_project = project;
    {
        const QSignalBlocker blocker(m_targets);
        m_targets->clear();
        for (int i = 0; i < project.runs.size(); ++i) {
            m_targets->addItem(project.runs[i].name, i);
            m_targets->setItemData(i, project.runs[i].text(), Qt::ToolTipRole);
        }
        m_targets->addItem(tr("Current File"), kCurrentFile);
        if (keepTarget && m_targets->findText(selected) >= 0)
            m_targets->setCurrentText(selected);
    }
    targetChanged();
}

void RunController::targetChanged()
{
    const Command *command = target();
    QHash<QString, QString> chosen;
    for (auto it = m_options.cbegin(); it != m_options.cend(); ++it)
        chosen[it.key()] = it.value()->currentData().toString();
    qDeleteAll(m_optionItems); // and with them the boxes
    m_optionItems.clear();
    m_options.clear();
    const QJsonArray options = command ? command->details[u"options"].toArray() : QJsonArray();
    for (const QJsonValue &option : options) {
        auto *box = new QComboBox;
        box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        box->setToolTip(option[u"name"].toString());
        for (const QJsonValue &choice : option[u"choices"].toArray()) {
            const QString value = choice.isString() ? choice.toString() : choice[u"value"].toString();
            box->addItem(choice[u"name"].toString(value), value);
        }
        const QString id = option[u"id"].toString();
        box->setCurrentIndex(qMax(0, box->findData(chosen.value(id))));
        m_options[id] = box;
        m_optionItems << m_toolBar->insertWidget(m_runAction, box);
    }
    m_devices.setSource(command ? command->details[u"devices"].toObject() : QJsonObject(),
                        command ? command->folder : QString());
    fillProjectMenu();
    updateActions();
}

void RunController::showDevices()
{
    const QString selected = m_deviceList->currentData().toString();
    m_deviceList->clear();
    for (const Device &device : m_devices.devices())
        m_deviceList->addItem(device.offline ? tr("Start %1").arg(device.name) : device.name, device.id);
    if (m_deviceList->count() == 0)
        m_deviceList->addItem(tr("No devices"));
    m_deviceList->setCurrentIndex(qMax(0, m_deviceList->findData(selected)));

    if (!m_emulatorTimer.isActive())
        return;
    for (const Device &device : m_devices.devices()) {
        if (device.emulator && !device.offline && !m_devicesBefore.contains(device.id)) {
            m_emulatorTimer.stop();
            m_deviceList->setCurrentIndex(m_deviceList->findData(device.id));
            startOn(device.id);
            return;
        }
    }
    if (m_emulatorWait.hasExpired(120000)) {
        m_emulatorTimer.stop();
        emit consoleOutput(tr("The emulator did not become ready.\n"));
        updateActions();
    }
}

void RunController::updateActions()
{
    const bool busy = isRunning() || m_emulatorTimer.isActive() || m_preparing;
    const Command *command = target();
    m_deviceItem->setVisible(!m_devices.source().isEmpty());
    m_targets->setEnabled(!busy);
    m_deviceList->setEnabled(!busy);
    for (QComboBox *box : std::as_const(m_options))
        box->setEnabled(!busy);
    m_runAction->setEnabled(!busy && !m_project.root.isEmpty());
    m_debugAction->setEnabled((!busy && !m_project.root.isEmpty()) || m_debugger->state() == Debugger::Paused);
    m_debugAction->setText(m_debugger->state() == Debugger::Paused ? tr("Continue") : tr("Debug"));
    m_stopAction->setEnabled(busy);
    const QJsonObject controls = isRunning() ? m_controls
        : command ? command->details[u"controls"].toObject() : QJsonObject();
    m_reloadAction->setVisible(controls.contains(u"reload"));
    m_restartAction->setVisible(controls.contains(u"restart"));
    m_reloadAction->setEnabled(isRunning() && m_reloadReady);
    m_restartAction->setEnabled(isRunning() && m_reloadReady);
    m_cancelAction->setEnabled(m_task.isRunning());
    if (m_menu) {
        const QList<QAction *> actions = m_menu->actions();
        for (QAction *action : actions)
            if (action->data().toBool())
                action->setEnabled(!m_task.isRunning());
    }
}

// ---- Running ----

bool RunController::isRunning() const
{
    return m_app.isRunning() || m_debugger->isActive();
}

void RunController::begin(bool debug)
{
    if (isRunning() || m_preparing || m_emulatorTimer.isActive() || m_project.root.isEmpty())
        return;
    emit aboutToRun();
    m_debug = debug;
    if (!target()) {
        debug ? debugCurrentFile() : runCurrentFile();
    } else if (debug && !target()->details[u"debug"].isObject()) {
        emit consoleRequested();
        emit consoleOutput(tr("\nFide does not know how to debug \"%1\". Choose something else next to the Run button, such as "
                              "Current File.\n").arg(target()->name));
    } else if (m_devices.source().isEmpty()) {
        startOn({});
    } else {
        const int index = m_deviceList->currentIndex();
        if (index < 0 || index >= m_devices.devices().size()) {
            emit consoleRequested();
            emit consoleOutput(tr("\nNo device to run on. %1 Then choose Project > Refresh Devices.\n")
                                   .arg(m_devices.source()[u"hint"].toString()));
        } else if (const Device device = m_devices.devices()[index]; device.offline) {
            launchEmulator(device);
        } else {
            startOn(device.id);
        }
    }
}

void RunController::startOn(const QString &device)
{
    const Command *command = target();
    if (!command)
        return;
    Variables variables;
    if (!device.isEmpty())
        variables[QStringLiteral("device")] = {device};
    for (auto it = m_options.cbegin(); it != m_options.cend(); ++it)
        variables[it.key()] = {it.value()->currentData().toString()};
    if (m_debug) {
        startDebugger(command->details[u"debug"].toObject(), command->folder, variables, command->details);
        return;
    }
    QList<Command> before;
    for (const QString &line : lines(command->details[u"before"]))
        before << Command::parse(command->name, line, command->folder).with(variables);
    prepare(before, [this, all = command->with(variables)] { start(all); });
}

void RunController::prepare(QList<Command> commands, const std::function<void()> &done)
{
    if (commands.isEmpty()) {
        m_preparing = false;
        done();
        updateActions();
        return;
    }
    const Command first = commands.takeFirst(); // before the rest is copied
    m_preparing = runTask(first, [this, commands, done](bool ok) {
        m_preparing = false;
        if (ok)
            prepare(commands, done);
        updateActions();
    });
    updateActions();
}

void RunController::start(const Command &command)
{
    m_reloadReady = false;
    m_recentOutput.clear();
    emit consoleRequested();
    emit consoleOutput(QStringLiteral("\n$ %1\n").arg(command.text()));
    m_controls = command.details[u"controls"].toObject();
    const QString error = m_app.start(command.program, command.arguments, command.folder);
    if (!error.isEmpty()) {
        m_controls = {};
        emit consoleOutput(error + u'\n');
        return;
    }
    updateActions();
    emit started(command.details);
    emit runningChanged(true);
}

void RunController::runCurrentFile()
{
    const QString path = currentFile ? currentFile() : QString();
    const Language language = Languages::forFile(path);
    if (language->preview) {
        emit previewRequested(path);
        return;
    }
    const QString interpreter = language->interpreter;
    if (path.isEmpty() || interpreter.isEmpty()) {
        emit consoleRequested();
        emit consoleOutput(path.isEmpty() ? tr("\nOpen a file to run it.\n")
                                          : tr("\nFide does not know how to run %1. A plugin may add this, or you can add a "
                                               "command with Project > Edit Project Commands.\n").arg(QFileInfo(path).fileName()));
        return;
    }
    start({tr("Current File"), interpreter, {QDir::toNativeSeparators(path)}, m_project.root, {}, {}});
}

// ---- Debugging ----

void RunController::debug()
{
    if (m_debugger->state() == Debugger::Paused)
        m_debugger->resume();
    else
        begin(true);
}

void RunController::debugCurrentFile()
{
    const QString path = currentFile ? currentFile() : QString();
    const QString language = Languages::forFile(path)->id;
    const ServerInfo debugger = Debugger::forLanguage(language);
    // One for all languages, or a list with some for certain ones.
    const QJsonValue file = debugger.data[u"file"];
    QJsonObject configuration = file.toObject();
    for (const QJsonValue &option : file.toArray())
        if (configuration.isEmpty() && (!option.toObject().contains(u"languages") || option[u"languages"].toArray().contains(language)))
            configuration = option.toObject();
    if (path.isEmpty() || configuration.isEmpty()) {
        emit consoleRequested();
        emit consoleOutput(path.isEmpty() ? tr("\nOpen a file to debug it.\n")
                                          : tr("\nFide does not know how to debug %1 by itself.\n").arg(QFileInfo(path).fileName()));
        return;
    }
    configuration[u"with"] = debugger.key;
    startDebugger(configuration, m_project.root, {});
}

void RunController::debugProgram(const QString &path)
{
    if (isRunning() || m_preparing || m_project.root.isEmpty())
        return;
    emit aboutToRun();
    for (const ServerInfo &debugger : Languages::servers())
        if (debugger.isDebugger && debugger.data[u"programs"].toBool())
            return startDebugger({{QStringLiteral("with"), debugger.key}, {QStringLiteral("program"), path}}, m_project.root, {});
}

void RunController::runTest(const TestMark &test, const QString &path, bool debug)
{
    if (debug && (isRunning() || m_preparing))
        return;
    const QJsonObject entry = TestFinder::entryFor(path, m_project.root);
    const Variables variables = TestFinder::variables(test, path, m_project.root);
    const QString folder = QDir(m_project.root).filePath(fillIn(entry[u"folder"], variables).toString());
    emit aboutToRun();
    if (!debug) {
        const Command command = Command::parse(test.id, entry[u"command"].toString(), QDir::cleanPath(folder)).with(variables);
        runTask(command, [this, path, id = test.id](bool ok) { emit testFinished(path, id, ok); });
    } else if (entry[u"debug"].isObject()) {
        startDebugger(entry[u"debug"].toObject(), QDir::cleanPath(folder), variables, {{QStringLiteral("title"), test.id}});
    } else {
        emit consoleRequested();
        emit consoleOutput(tr("\nFide does not know how to debug tests of this kind.\n"));
    }
}

void RunController::startDebugger(QJsonObject configuration, const QString &folder, Variables variables, const QJsonObject &details)
{
    const ServerInfo debugger = Debugger::find(configuration.take(u"with").toString());
    if (Languages::serverCommands(debugger.key).isEmpty()) {
        emit consoleRequested();
        emit consoleOutput(debugger.key.isEmpty() ? tr("\nThe debugger for this belongs to a plugin that is not installed.\n")
                           : ManagedServers::available(debugger)
                               ? tr("\n%1 is not installed yet. Preferences > Languages can install it.\n").arg(debugger.name)
                               : tr("\n%1 was not found. %2\n").arg(debugger.name, debugger.installHint));
        return;
    }
    const QString file = currentFile ? currentFile() : QString();
    // A place for what is built only to debug it.
    const QString place = Settings::dataDir() + QStringLiteral("/debug/")
        + QString::fromLatin1(QCryptographicHash::hash((folder + u'\n' + file).toUtf8(), QCryptographicHash::Sha1).toHex().first(12));
    QDir().mkpath(place);
#ifdef Q_OS_WIN
    const QString suffix = QStringLiteral(".exe");
#else
    const QString suffix;
#endif
    if (!variables.contains(QStringLiteral("file")))
        variables[QStringLiteral("file")] = {QDir::toNativeSeparators(file)};
    variables[QStringLiteral("folder")] = {QDir::toNativeSeparators(folder)};
    variables[QStringLiteral("out")] = {QDir::toNativeSeparators(place + QStringLiteral("/program") + suffix)};
    variables[QStringLiteral("exe")] = {suffix};
    // ${tool:python} is the one that would run it, such as that of a virtual environment.
    QJsonObject launch = debugger.data[u"launch"].toObject();
    const QString text = QString::fromUtf8(QJsonDocument(QJsonArray{launch, configuration}).toJson());
    static const QRegularExpression tool(QStringLiteral("\\$\\{(tool:([^}]+))\\}"));
    for (auto it = tool.globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        const QString found = Tools::find(match.captured(2), folder);
        variables[match.captured(1)] = {QDir::toNativeSeparators(found.isEmpty() ? match.captured(2) : found)};
    }
    const QStringList before = lines(configuration.take(u"before"));
    const QJsonObject controls = configuration.take(u"controls").toObject();
    const QStringList arguments = lines(configuration.take(u"arguments"));
    configuration.remove(u"languages");
    // The name of a run command still has its placeholders in the details.
    const QString name = details[u"title"].toString(details.contains(u"name") && target() ? target()->name : QString());
    for (auto it = configuration.begin(); it != configuration.end(); ++it)
        launch[it.key()] = it.value();
    launch = fillIn(launch, variables).toObject();
    QList<Command> commands;
    for (const QString &line : before)
        commands << Command::parse(tr("Build"), line, folder).with(variables);
    prepare(commands, [this, debugger, arguments, launch, folder, controls, details, name] {
        m_reloadReady = false;
        m_controls = controls;
        emit consoleRequested();
        emit consoleOutput(tr("\nDebugging %1\n").arg(name.isEmpty() ? QFileInfo(launch.value(u"program").toString()).fileName() : name));
        m_debugger->start(debugger, launch, folder, arguments);
        if (m_debugger->isActive())
            emit started(details);
    });
}

void RunController::sendInput(const QString &line)
{
    if (!m_debugger->isActive()) {
        m_app.write(line.toUtf8() + '\n');
        return;
    }
    if (m_debugger->state() != Debugger::Paused) {
        emit consoleOutput(tr("Expressions can be entered here while the program is paused.\n"));
        return;
    }
    emit consoleOutput(QStringLiteral("> %1\n").arg(line));
    m_debugger->evaluate(line, QStringLiteral("repl"), [this](bool, const DebugVariable &value) {
        if (!value.value.isEmpty())
            emit consoleOutput(value.value.endsWith(u'\n') ? value.value : value.value + u'\n');
    });
}

void RunController::launchEmulator(const Device &emulator)
{
    m_devicesBefore.clear();
    for (const Device &device : m_devices.devices())
        if (!device.offline)
            m_devicesBefore.insert(device.id);
    if (openEmulator && openEmulator(emulator.id)) {
        waitForEmulator();
        return;
    }
    const Command command = Command::parse(tr("Start %1").arg(emulator.name),
                                           m_devices.source()[u"startEmulator"].toString(), target()->folder)
                                .with({{QStringLiteral("device"), {emulator.id}}});
    runTask(command, [this](bool ok) {
        if (ok)
            waitForEmulator();
    });
}

void RunController::waitForEmulator()
{
    emit consoleRequested();
    emit consoleOutput(tr("\nWaiting for the emulator…\n"));
    m_emulatorWait.start();
    m_emulatorTimer.start();
    updateActions();
}

void RunController::stop()
{
    if (m_emulatorTimer.isActive()) {
        m_emulatorTimer.stop();
        updateActions();
    }
    if (m_preparing)
        m_task.stop();
    m_debugger->stop();
    m_app.stop();
}

void RunController::stopAll()
{
    m_emulatorTimer.stop();
    m_taskDone = {};
    m_preparing = false;
    m_debugger->kill();
    m_app.stop();
    m_task.stop();
}

void RunController::sendControl(const QString &name)
{
    if (m_debugger->isActive() && m_reloadReady)
        m_debugger->custom(m_controls[name].toString());
    else if (m_app.isRunning() && m_reloadReady)
        m_app.write(m_controls[name].toString().toUtf8());
}

void RunController::fileSaved(const QString &path)
{
    if (m_reloadReady && m_controls[u"reloadOnSave"].toArray().contains(QFileInfo(path).suffix()))
        m_reloadTimer.start();
}

// ---- Tasks ----

bool RunController::runTask(const Command &command, Done done)
{
    emit taskOutputRequested();
    if (m_task.isRunning()) {
        emit taskOutput(tr("%1 is still running.\n").arg(m_taskName));
        return false;
    }
    emit taskOutput(QStringLiteral("\n$ %1\n").arg(command.text()));
    const QString error = m_task.start(command.program, command.arguments, command.folder);
    if (!error.isEmpty()) {
        emit taskOutput(error + u'\n');
        return false;
    }
    m_taskName = command.name;
    m_taskDone = std::move(done);
    updateActions();
    return true;
}

void RunController::promptTask(const Command &command)
{
    Variables variables;
    const QJsonArray questions = command.details[u"ask"].toArray();
    for (const QJsonValue &question : questions) {
        const QString label = question[u"name"].toString();
        QString answer;
        if (question[u"choices"].isArray()) {
            QStringList choices;
            for (const QJsonValue &choice : question[u"choices"].toArray())
                if (choice.isString() || Project::matches(choice[u"when"], command.folder))
                    choices << (choice.isString() ? choice.toString() : choice[u"value"].toString());
            if (choices.isEmpty()) {
                emit taskOutputRequested();
                emit taskOutput(tr("\n%1 has nothing to choose from in this project.\n").arg(command.name));
                return;
            }
            bool ok = false;
            answer = QInputDialog::getItem(m_window, command.name, label, choices, 0, false, &ok);
            if (!ok)
                return;
        } else {
            answer = QInputDialog::getText(m_window, command.name, label).trimmed();
        }
        if (answer.isEmpty())
            return;
        variables[question[u"id"].toString()] =
            question[u"split"].toBool() ? answer.split(u' ', Qt::SkipEmptyParts) : QStringList{answer};
    }
    runTask(command.with(variables));
}

void RunController::promptCommand()
{
    const QString line = QInputDialog::getText(m_window, tr("Run a Command"), tr("Command, run in the project folder:"));
    Command command = Command::parse({}, line, m_project.root);
    command.name = command.program;
    if (!command.program.isEmpty())
        runTask(command);
}
