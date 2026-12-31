#include "runcontroller.h"

#include "languages.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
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
      m_deviceList(new QComboBox), m_modes(new QComboBox)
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
                            [this] { hotReload(false); });
    m_restartAction = action(tr("Hot Restart"), Shape::Circle,
                             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F5), [this] { hotReload(true); });
    m_cancelAction = new QAction(tr("Cancel Running Task"), this);
    connect(m_cancelAction, &QAction::triggered, this, [this] { m_task.stop(); });

    for (QComboBox *box : {m_targets, m_deviceList, m_modes})
        box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_targets->setToolTip(tr("What to run"));
    m_deviceList->setToolTip(tr("Device"));
    m_modes->setToolTip(tr("Build mode"));
    m_modes->addItem(tr("Debug"), QStringLiteral("debug"));
    m_modes->addItem(tr("Profile"), QStringLiteral("profile"));
    m_modes->addItem(tr("Release"), QStringLiteral("release"));

    m_toolBar->setObjectName(QStringLiteral("runToolBar"));
    m_toolBar->setMovable(false);
    m_toolBar->addWidget(m_targets);
    m_deviceItem = m_toolBar->addWidget(m_deviceList);
    m_modeItem = m_toolBar->addWidget(m_modes);
    m_toolBar->addActions({m_runAction, m_stopAction, m_reloadAction, m_restartAction});

    connect(m_targets, &QComboBox::currentIndexChanged, this, &RunController::updateActions);
    connect(&m_devices, &FlutterDevices::changed, this, &RunController::showDevices);

    connect(&m_app, &ProcessRunner::output, this, [this](const QString &text) {
        emit consoleOutput(text);
        if (m_flutterRunning && !m_reloadReady) {
            m_recentOutput = (m_recentOutput + text).right(2000); // the line may arrive in pieces
            if (m_recentOutput.contains(QStringLiteral("Flutter run key commands"))) {
                m_reloadReady = true;
                updateActions();
            }
        }
    });
    connect(&m_app, &ProcessRunner::finished, this, [this](int code, bool stopped) {
        emit consoleOutput(stopped ? tr("\nStopped.\n") : tr("\nFinished with exit code %1.\n").arg(code));
        m_flutterRunning = false;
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
    connect(&m_reloadTimer, &QTimer::timeout, this, [this] { hotReload(false); });
    m_emulatorTimer.setInterval(4000);
    connect(&m_emulatorTimer, &QTimer::timeout, &m_devices, &FlutterDevices::refresh);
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
                                            [this, command] { runTask(command); });
        action->setStatusTip(command.text());
        action->setEnabled(!m_task.isRunning());
        action->setData(true); // a task
    }
    if (isFlutter()) {
        m_menu->addSection(tr("Flutter"));
        m_menu->addAction(tr("Build…"), this, &RunController::promptBuild);
        m_menu->addAction(tr("Add Package…"), this, &RunController::promptAddPackage);
        m_menu->addAction(tr("Refresh Devices"), &m_devices, &FlutterDevices::refresh);
    }
    m_menu->addSeparator();
    if (!m_project.root.isEmpty()) {
        m_menu->addAction(tr("Run a Command…"), this, &RunController::promptCommand);
        m_menu->addAction(tr("Edit Project Commands"), this, &RunController::editCommandsRequested);
    }
    m_menu->addAction(m_cancelAction);
}

void RunController::setProject(const Project &project)
{
    const bool sameProject = project.root == m_project.root;
    const bool hadFlutter = isFlutter();
    const QString selected = m_targets->currentText();
    m_project = project;

    const QSignalBlocker blocker(m_targets);
    m_targets->clear();
    // The user's own commands come first.
    int index = 0;
    for (; index < project.runs.size() && project.runs[index].group == u"Custom"; ++index)
        m_targets->addItem(project.runs[index].name, index);
    if (isFlutter())
        m_targets->addItem(tr("Flutter App"), FlutterApp);
    for (; index < project.runs.size(); ++index)
        m_targets->addItem(project.runs[index].name, index);
    m_targets->addItem(tr("Current File"), CurrentFile);
    for (int i = 0; i < m_targets->count(); ++i)
        if (const int run = m_targets->itemData(i).toInt(); run >= 0)
            m_targets->setItemData(i, project.runs[run].text(), Qt::ToolTipRole);
    if (sameProject && m_targets->findText(selected) >= 0)
        m_targets->setCurrentText(selected);

    if (!isFlutter())
        m_devices.clear();
    else if (!sameProject || !hadFlutter)
        m_devices.refresh();
    fillProjectMenu();
    updateActions();
}

void RunController::showDevices()
{
    const QString selected = m_deviceList->currentData().toString();
    m_deviceList->clear();
    for (const FlutterDevice &device : m_devices.devices())
        m_deviceList->addItem(device.offline ? tr("Start %1").arg(device.name) : device.name, device.id);
    if (m_deviceList->count() == 0)
        m_deviceList->addItem(tr("No devices"));
    m_deviceList->setCurrentIndex(qMax(0, m_deviceList->findData(selected)));

    if (!m_emulatorTimer.isActive())
        return;
    for (const FlutterDevice &device : m_devices.devices()) {
        if (device.emulator && !device.offline && !m_devicesBefore.contains(device.id)) {
            m_emulatorTimer.stop();
            m_deviceList->setCurrentIndex(m_deviceList->findData(device.id));
            runFlutter(device.id);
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
    const bool running = m_app.isRunning();
    const bool flutter = m_targets->currentData().toInt() == FlutterApp && m_targets->count() > 0 && isFlutter();
    m_deviceItem->setVisible(flutter);
    m_modeItem->setVisible(flutter);
    for (QComboBox *box : {m_targets, m_deviceList, m_modes})
        box->setEnabled(!running);
    m_runAction->setEnabled(!running && !m_emulatorTimer.isActive() && !m_project.root.isEmpty());
    m_stopAction->setEnabled(running || m_emulatorTimer.isActive());
    m_reloadAction->setVisible(isFlutter());
    m_restartAction->setVisible(isFlutter());
    m_reloadAction->setEnabled(running && m_reloadReady);
    m_restartAction->setEnabled(running && m_reloadReady);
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
    if (m_app.isRunning() || m_project.root.isEmpty())
        return;
    emit aboutToRun();
    const int target = m_targets->currentData().toInt();
    if (target == CurrentFile) {
        runCurrentFile();
    } else if (target != FlutterApp) {
        runCommand(m_project.runs[target]);
    } else {
        const int index = m_deviceList->currentIndex();
        if (index < 0 || index >= m_devices.devices().size()) {
            emit consoleRequested();
            emit consoleOutput(tr("\nNo device to run on. Connect one, then choose Project > Refresh Devices. "
                                  "Project > Doctor shows what Flutter is missing.\n"));
        } else if (const FlutterDevice device = m_devices.devices()[index]; device.offline) {
            launchEmulator(device);
        } else {
            runFlutter(device.id);
        }
    }
}

void RunController::runCommand(const Command &command)
{
    emit consoleRequested();
    emit consoleOutput(QStringLiteral("\n$ %1\n").arg(command.text()));
    const QString error = m_app.start(command.program, command.arguments, command.folder);
    if (!error.isEmpty()) {
        emit consoleOutput(error + u'\n');
        return;
    }
    updateActions();
    emit runningChanged(true);
}

void RunController::runFlutter(const QString &device)
{
    m_flutterRunning = true;
    m_reloadReady = false;
    m_recentOutput.clear();
    runCommand({tr("Flutter App"), QStringLiteral("flutter"),
                {QStringLiteral("run"), QStringLiteral("--") + m_modes->currentData().toString(), QStringLiteral("-d"),
                 device}, m_project.flutterRoot, {}});
}

void RunController::runCurrentFile()
{
    const QString path = currentFile ? currentFile() : QString();
    const QString interpreter = Languages::forFile(path)->interpreter;
    if (path.isEmpty() || interpreter.isEmpty()) {
        emit consoleRequested();
        emit consoleOutput(path.isEmpty() ? tr("\nOpen a file to run it.\n")
                                          : tr("\nFide does not know how to run %1. You can add a command with "
                                               "Project > Edit Project Commands.\n").arg(QFileInfo(path).fileName()));
        return;
    }
    runCommand({tr("Current File"), interpreter, {QDir::toNativeSeparators(path)}, m_project.root, {}});
}

void RunController::launchEmulator(const FlutterDevice &emulator)
{
    m_devicesBefore.clear();
    for (const FlutterDevice &device : m_devices.devices())
        if (!device.offline)
            m_devicesBefore.insert(device.id);
    const bool started = runTask({tr("Start %1").arg(emulator.name), QStringLiteral("flutter"),
                                  {QStringLiteral("emulators"), QStringLiteral("--launch"), emulator.id},
                                  m_project.flutterRoot, {}}, [this](bool ok) {
        if (!ok)
            return;
        emit consoleRequested();
        emit consoleOutput(tr("\nWaiting for the emulator…\n"));
        m_emulatorWait.start();
        m_emulatorTimer.start();
        updateActions();
    });
    Q_UNUSED(started)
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

void RunController::hotReload(bool restart)
{
    if (m_app.isRunning() && m_reloadReady)
        m_app.write(restart ? "R" : "r");
}

void RunController::fileSaved(const QString &path)
{
    if (m_reloadReady && path.endsWith(u".dart"))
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

void RunController::promptBuild()
{
    const QDir root(m_project.flutterRoot);
    QStringList targets;
    if (root.exists(QStringLiteral("android")))
        targets << QStringLiteral("apk") << QStringLiteral("appbundle");
    if (root.exists(QStringLiteral("web")))
        targets << QStringLiteral("web");
    // Desktop and iOS apps can only be built on their own platform.
#if defined(Q_OS_MACOS)
    for (const QString &platform : {QStringLiteral("macos"), QStringLiteral("ios")})
#elif defined(Q_OS_WIN)
    for (const QString &platform : {QStringLiteral("windows")})
#else
    for (const QString &platform : {QStringLiteral("linux")})
#endif
        if (root.exists(platform))
            targets << platform;
    if (targets.isEmpty()) {
        emit taskOutputRequested();
        emit taskOutput(tr("\nThis project has no platform that can be built here.\n"));
        return;
    }
    QStringList choices;
    for (const QString &target : std::as_const(targets))
        choices << target + QStringLiteral(" --release") << target + QStringLiteral(" --debug");
    bool ok = false;
    const QString choice = QInputDialog::getItem(m_window, tr("Build"), tr("Build:"), choices, 0, false, &ok);
    if (ok)
        runTask({QStringLiteral("flutter build ") + choice, QStringLiteral("flutter"),
                 QStringList{QStringLiteral("build")} + choice.split(u' '), m_project.flutterRoot, {}});
}

void RunController::promptAddPackage()
{
    const QStringList names = QInputDialog::getText(m_window, tr("Add Package"),
                                                    tr("Packages from pub.dev, such as http or provider:^6.0.0:"))
                                  .split(u' ', Qt::SkipEmptyParts);
    if (!names.isEmpty())
        runTask({tr("Add Package"), QStringLiteral("flutter"),
                 QStringList{QStringLiteral("pub"), QStringLiteral("add")} + names, m_project.root, {}});
}

void RunController::promptCommand()
{
    QStringList parts = QProcess::splitCommand(
        QInputDialog::getText(m_window, tr("Run a Command"), tr("Command, run in the project folder:")));
    if (parts.isEmpty())
        return;
    const QString program = parts.takeFirst();
    runTask({program, program, parts, m_project.root, {}});
}
