#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

struct Device {
    QString id;
    QString name;
    bool emulator = false;
    bool offline = false; // an emulator that has to be started first
};

// The devices an app can run on, found with the commands a plugin gives.
// Asking may take a while, so it happens in the background.
class Devices : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    // The "devices" object of a run command. Looks for devices if it is a new one.
    void setSource(const QJsonObject &source, const QString &folder);
    void refresh();
    const QJsonObject &source() const { return m_source; }
    const QList<Device> &devices() const { return m_devices; }

    static QList<Device> parseDevices(const QJsonObject &source, const QByteArray &output);
    static QList<Device> parseEmulators(const QJsonObject &source, const QByteArray &output);

signals:
    void changed();

private:
    void run(const QString &line, std::function<void(const QByteArray &)> callback);

    QJsonObject m_source;
    QString m_folder;
    QList<Device> m_devices;
    int m_request = 0;
};
