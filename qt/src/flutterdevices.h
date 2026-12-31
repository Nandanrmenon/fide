#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <functional>

struct FlutterDevice {
    QString id;
    QString name;
    bool emulator = false;
    bool offline = false; // an emulator that has to be started first
};

// The devices Flutter can run on. Asking takes a while, so it happens in the background.
class FlutterDevices : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    void refresh();
    void clear();
    const QList<FlutterDevice> &devices() const { return m_devices; }

    // Parses `flutter devices --machine` and `flutter emulators`.
    static QList<FlutterDevice> parseDevices(const QByteArray &output);
    static QList<FlutterDevice> parseEmulators(const QByteArray &output);

signals:
    void changed();

private:
    void flutter(const QStringList &arguments, std::function<void(const QByteArray &)> callback);

    QList<FlutterDevice> m_devices;
    int m_request = 0;
};
