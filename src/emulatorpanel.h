#pragma once

#include "emulatorclient.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

class EmulatorScreen;
class QAction;
class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QToolBar;

// Runs an Android emulator inside Fide, without a window of its own.
class EmulatorPanel : public QWidget
{
    Q_OBJECT

public:
    explicit EmulatorPanel(QWidget *parent = nullptr);

    // Shows a virtual device, starting it if needed. False if there is no such device.
    bool open(const QString &id);
    bool isConnected() const { return m_client.isConnected(); }

    // Shuts down what Fide started. Emulators save their state, which takes a moment, so this
    // only asks them to.
    static void stopStarted();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void look();
    void start(const Emulator &emulator);
    void stop();
    void setMessage(const QString &text);
    void updateActions();
    Emulator current() const;

    EmulatorClient m_client;
    QComboBox *m_devices;
    QPushButton *m_start;
    QToolBar *m_buttons;
    QStackedWidget *m_pages;
    QLabel *m_message;
    EmulatorScreen *m_screen;
    QTimer m_looking; // for an emulator to connect to
    QTimer m_alive;
    QList<Emulator> m_known;
    QString m_starting; // id
    QString m_log;
    QElapsedTimer m_startTime;
    int m_turns = 0;
};
