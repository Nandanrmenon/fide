#pragma once

#include "devices.h"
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
    void refreshDevices() { m_devices.refresh(); }
    void stop();
    // Stops everything without waiting.
    void stopAll();
    bool isRunning() const { return m_app.isRunning(); }
    void sendInput(const QString &line) { m_app.write(line.toUtf8() + '\n'); }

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
    void editCommandsRequested();

private:
    static constexpr int kCurrentFile = -1; // otherwise an index in m_project.runs

    // The chosen run command, or null for the current file.
    const Command *target() const;
    void targetChanged();
    void fillProjectMenu();
    void start(const Command &command);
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
