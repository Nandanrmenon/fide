#pragma once

#include "devices.h"
#include "processrunner.h"
#include "project.h"
#include "testfinder.h"

#include <QElapsedTimer>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <functional>

class QAction;
class QComboBox;
class Debugger;
class QMenu;
class QToolBar;

// Runs the project and its tasks, whatever kind of project it is.
class RunController : public QObject
{
    Q_OBJECT

public:
    RunController(Debugger *debugger, QWidget *window);

    QToolBar *toolBar() const { return m_toolBar; }
    void fillMenu(QMenu *menu);

    void setProject(const Project &project);
    void run() { begin(false); }
    // Runs the same in the debugger, or goes on if it is paused.
    void debug();
    void debugProgram(const QString &path);
    // A test or a group of them in a file of the project.
    void runTest(const TestMark &test, const QString &path, bool debug);
    QAction *debugAction() const { return m_debugAction; }
    void refreshDevices() { m_devices.refresh(); }
    void stop();
    // Stops everything without waiting.
    void stopAll();
    // Also in the debugger.
    bool isRunning() const;
    // While it is debugged, this is an expression for the debugger.
    void sendInput(const QString &line);

    using Done = std::function<void(bool ok)>;
    bool runTask(const Command &command, Done done = {});
    // Reloads a running app that supports it after a source file was saved.
    void fileSaved(const QString &path);

    std::function<QString()> currentFile;
    // Shows an emulator inside Fide and starts it; false if that is not possible.
    std::function<bool(const QString &id)> openEmulator;

signals:
    void aboutToRun();
    void started(const QJsonObject &command);
    void previewRequested(const QString &path);
    void consoleOutput(const QString &text);
    void taskOutput(const QString &text);
    void consoleRequested();
    void taskOutputRequested();
    void runningChanged(bool running);
    void taskFinished();
    void testRequested(); // the one at the cursor
    void testFinished(const QString &path, const QString &id, bool passed);
    void editCommandsRequested();

private:
    static constexpr int kCurrentFile = -1; // otherwise an index in m_project.runs

    // The chosen run command, or null for the current file.
    const Command *target() const;
    void targetChanged();
    void fillProjectMenu();
    void begin(bool debug);
    void start(const Command &command);
    // Runs the commands one after the other, and goes on if all of them worked.
    void prepare(QList<Command> commands, const std::function<void()> &done);
    void debugCurrentFile();
    // The configuration is what a plugin has for the program; it names the debugger.
    void startDebugger(QJsonObject configuration, const QString &folder, Variables variables, const QJsonObject &details = {});
    void startOn(const QString &device);
    void runCurrentFile();
    void launchEmulator(const Device &emulator);
    void waitForEmulator();
    void showDevices();
    void updateActions();
    void sendControl(const QString &name);
    // Asks for the values a task needs, then runs it.
    void promptTask(const Command &command);
    void promptCommand();

    QWidget *m_window;
    Debugger *m_debugger;
    bool m_debug = false; // how to start once the device is there
    bool m_preparing = false;
    Project m_project;
    ProcessRunner m_app;
    ProcessRunner m_task;
    Done m_taskDone;
    QString m_taskName;
    Devices m_devices;

    QToolBar *m_toolBar;
    QComboBox *m_targets;
    QComboBox *m_deviceList;
    QAction *m_deviceItem;
    QHash<QString, QComboBox *> m_options; // of the chosen command, such as the build mode
    QList<QAction *> m_optionItems;
    QAction *m_runAction;
    QAction *m_debugAction;
    QAction *m_testAction;
    QAction *m_stopAction;
    QAction *m_reloadAction;
    QAction *m_restartAction;
    QAction *m_cancelAction;
    QMenu *m_menu = nullptr;

    QJsonObject m_controls; // of the running command
    bool m_reloadReady = false;
    QString m_recentOutput;
    QTimer m_reloadTimer;
    QTimer m_emulatorTimer;
    QElapsedTimer m_emulatorWait;
    QSet<QString> m_devicesBefore;
};
