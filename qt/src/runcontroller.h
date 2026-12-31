#pragma once

#include "flutterdevices.h"
#include "processrunner.h"
#include "project.h"

#include <QElapsedTimer>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <functional>

class QAction;
class QComboBox;
class QMenu;
class QToolBar;

// Runs the project and its tasks, whatever kind of project it is.
class RunController : public QObject
{
    Q_OBJECT

public:
    explicit RunController(QWidget *window);

    QToolBar *toolBar() const { return m_toolBar; }
    void fillMenu(QMenu *menu);

    void setProject(const Project &project);
    void run();
    void stop();
    // Stops everything without waiting.
    void stopAll();
    bool isRunning() const { return m_app.isRunning(); }
    void sendInput(const QString &line) { m_app.write(line.toUtf8() + '\n'); }

    using Done = std::function<void(bool ok)>;
    bool runTask(const Command &command, Done done = {});
    // Hot reloads a running Flutter app after a source file was saved.
    void fileSaved(const QString &path);

    std::function<QString()> currentFile;

signals:
    void aboutToRun();
    void consoleOutput(const QString &text);
    void taskOutput(const QString &text);
    void consoleRequested();
    void taskOutputRequested();
    void runningChanged(bool running);
    void taskFinished();
    void editCommandsRequested();

private:
    enum Target { FlutterApp = -1, CurrentFile = -2 }; // otherwise an index in m_project.runs

    void fillProjectMenu();
    void runCommand(const Command &command);
    void runFlutter(const QString &device);
    void runCurrentFile();
    void launchEmulator(const FlutterDevice &emulator);
    void showDevices();
    void updateActions();
    void hotReload(bool restart);
    void promptBuild();
    void promptAddPackage();
    void promptCommand();
    bool isFlutter() const { return !m_project.flutterRoot.isEmpty(); }

    QWidget *m_window;
    Project m_project;
    ProcessRunner m_app;
    ProcessRunner m_task;
    Done m_taskDone;
    QString m_taskName;
    FlutterDevices m_devices;

    QToolBar *m_toolBar;
    QComboBox *m_targets;
    QComboBox *m_deviceList;
    QComboBox *m_modes;
    QAction *m_deviceItem;
    QAction *m_modeItem;
    QAction *m_runAction;
    QAction *m_stopAction;
    QAction *m_reloadAction;
    QAction *m_restartAction;
    QAction *m_cancelAction;
    QMenu *m_menu = nullptr;

    bool m_flutterRunning = false;
    bool m_reloadReady = false;
    QString m_recentOutput;
    QTimer m_reloadTimer;
    QTimer m_emulatorTimer;
    QElapsedTimer m_emulatorWait;
    QSet<QString> m_devicesBefore;
};
