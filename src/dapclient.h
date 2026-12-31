#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>

#include <functional>

class QIODevice;
class QProcess;
class QTcpSocket;

// One connection to a debugger that speaks the Debug Adapter Protocol, over the input and output
// of its process or a local port.
class DapClient : public QObject
{
    Q_OBJECT

public:
    // Of a failed request the body is empty and the message says why.
    using Callback = std::function<void(bool ok, const QJsonObject &body, const QString &message)>;

    // The process is started by the owner.
    DapClient(QProcess *process, QObject *parent);
    // Keeps trying for a while, since the debugger may still be starting.
    DapClient(quint16 port, QObject *parent);

    void request(const QString &command, const QJsonObject &arguments, Callback callback = {});
    // Waits a moment until everything was sent.
    void flush();
    void respond(const QJsonObject &request, bool ok, const QJsonObject &body = {});

signals:
    void opened();
    void eventReceived(const QString &name, const QJsonObject &body);
    // The debugger wants something, and waits for respond().
    void requested(const QJsonObject &request);
    void closed();

private:
    void connectToPort();
    void send(QJsonObject message);
    void read();

    QPointer<QIODevice> m_device;
    QTcpSocket *m_socket = nullptr;
    quint16 m_port = 0;
    int m_tries = 0;
    bool m_open = false;
    QByteArray m_buffer;
    QHash<int, Callback> m_pending;
    int m_next = 1;
};
