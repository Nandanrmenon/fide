#include "runcontroller.h"

#include "languages.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QToolBar>

namespace {

enum class Shape { Play, Stop, Bolt, Circle };

// The style's own media icons are black, which can't be seen on a dark toolbar.
// These colours are readable on both light and dark ones.
QIcon actionIcon(Shape shape)
{
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(Qt::NoPen);
        switch (shape) {
        case Shape::Play:
            painter.setBrush(QColor(0x2e, 0xa0, 0x5a));
            painter.drawPolygon(QPolygonF({{4, 2}, {14, 8}, {4, 14}}));
            break;
        case Shape::Stop:
            painter.setBrush(QColor(0xd9, 0x4f, 0x4f));
            painter.drawRoundedRect(QRectF(3, 3, 10, 10), 1, 1);
            break;
        case Shape::Bolt:
            painter.setBrush(QColor(0xd1, 0x8b, 0x0f));
            painter.drawPolygon(QPolygonF({{9.5, 1}, {3, 9}, {7.5, 9}, {6.5, 15}, {13, 7}, {8.5, 7}}));
            break;
        case Shape::Circle: {
            const QColor color(0x3a, 0x8f, 0xdc);
            QPainterPath arc;
            arc.arcMoveTo(QRectF(3, 3, 10, 10), 40);
            arc.arcTo(QRectF(3, 3, 10, 10), 40, 290);
            painter.strokePath(arc, QPen(color, 2));
            painter.setBrush(color);
            painter.drawPolygon(QPolygonF({{14.5, 1.5}, {14.5, 7.5}, {8.5, 7.5}}));
            break;
        }
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace

RunController::RunController(QWidget *window)
    : QObject(window), m_window(window), m_toolBar(new QToolBar(tr("Run"), window)), m_targets(new QComboBox),
      m_deviceList(new QComboBox)
{
    const auto action = [&](const QString &text, Shape shape, const QKeySequence &shortcut, auto slot) {
        auto *a = new QAction(actionIcon(shape), text, this);
        a->setShortcut(shortcut);
        a->setToolTip(QStringLiteral("%1 (%2)").arg(text, shortcut.toString(QKeySequence::NativeText)));
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    m_runAction = action(tr("Run"), Shape::Play, QKeySequence(Qt::Key_F5), [this] { run(); });
    m_stopAction = action(tr("Stop"), Shape::Stop, QKeySequence(Qt::SHIFT | Qt::Key_F5), [this] { stop(); });
    m_reloadAction = action(tr("Hot Reload"), Shape::Bolt, QKeySequence(Qt::CTRL | Qt::Key_F5),
                            [this] { sendControl(QStringLiteral("reload")); });
    m_restartAction = action(tr("Hot Restart"), Shape::Circle,
                             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F5), [this] { sendControl(QStringLiteral("restart")); });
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
    m_toolBar->addActions({m_runAction, m_stopAction, m_reloadAction, m_restartAction});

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
    m_menu->addActions({m_runAction, m_stopAction, m_reloadAction, m_restartAction});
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
    const bool busy = m_app.isRunning() || m_emulatorTimer.isActive();
    const Command *command = target();
    m_deviceItem->setVisible(!m_devices.source().isEmpty());
    m_targets->setEnabled(!busy);
    m_deviceList->setEnabled(!busy);
    for (QComboBox *box : std::as_const(m_options))
        box->setEnabled(!busy);
    m_runAction->setEnabled(!busy && !m_project.root.isEmpty());
    m_stopAction->setEnabled(busy);
    const QJsonObject controls = m_app.isRunning() ? m_controls
        : command ? command->details[u"controls"].toObject() : QJsonObject();
    m_reloadAction->setVisible(controls.contains(u"reload"));
    m_restartAction->setVisible(controls.contains(u"restart"));
    m_reloadAction->setEnabled(m_app.isRunning() && m_reloadReady);
    m_restartAction->setEnabled(m_app.isRunning() && m_reloadReady);
    m_cancelAction->setEnabled(m_task.isRunning());
    if (m_menu) {
        const QList<QAction *> actions = m_menu->actions();
        for (QAction *action : actions)
            if (action->data().toBool())
                action->setEnabled(!m_task.isRunning());
    }
}

// ---- Running ----

void RunController::run()
{
    if (m_app.isRunning() || m_emulatorTimer.isActive() || m_project.root.isEmpty())
        return;
    emit aboutToRun();
    if (!target()) {
        runCurrentFile();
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
    start(command->with(variables));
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
    emit runningChanged(true);
}

void RunController::runCurrentFile()
{
    const QString path = currentFile ? currentFile() : QString();
    const QString interpreter = Languages::forFile(path)->interpreter;
    if (path.isEmpty() || interpreter.isEmpty()) {
        emit consoleRequested();
        emit consoleOutput(path.isEmpty() ? tr("\nOpen a file to run it.\n")
                                          : tr("\nFide does not know how to run %1. A plugin may add this, or you can add a "
                                               "command with Project > Edit Project Commands.\n").arg(QFileInfo(path).fileName()));
        return;
    }
    start({tr("Current File"), interpreter, {QDir::toNativeSeparators(path)}, m_project.root, {}, {}});
}

void RunController::launchEmulator(const Device &emulator)
{
    m_devicesBefore.clear();
    for (const Device &device : m_devices.devices())
        if (!device.offline)
            m_devicesBefore.insert(device.id);
    const Command command = Command::parse(tr("Start %1").arg(emulator.name),
                                           m_devices.source()[u"startEmulator"].toString(), target()->folder)
                                .with({{QStringLiteral("device"), {emulator.id}}});
    runTask(command, [this](bool ok) {
        if (!ok)
            return;
        emit consoleRequested();
        emit consoleOutput(tr("\nWaiting for the emulator…\n"));
        m_emulatorWait.start();
        m_emulatorTimer.start();
        updateActions();
    });
}

void RunController::stop()
{
    if (m_emulatorTimer.isActive()) {
        m_emulatorTimer.stop();
        updateActions();
    }
    m_app.stop();
}

void RunController::stopAll()
{
    m_emulatorTimer.stop();
    m_taskDone = {};
    m_app.stop();
    m_task.stop();
}

void RunController::sendControl(const QString &name)
{
    if (m_app.isRunning() && m_reloadReady)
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
