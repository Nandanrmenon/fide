#include "dapclient.h"

#include "lspclient.h"

#include <QJsonDocument>
#include <QLoggingCategory>
#include <QProcess>
#include <QTcpSocket>
#include <QTimer>

// QT_LOGGING_RULES=fide.debugger=true shows everything that is said.
Q_LOGGING_CATEGORY(lcDebugger, "fide.debugger", QtWarningMsg)

DapClient::DapClient(QProcess *process, QObject *parent) : QObject(parent), m_device(process), m_open(true)
{
    connect(process, &QProcess::readyReadStandardOutput, this, &DapClient::read);
    QTimer::singleShot(0, this, &DapClient::opened);
}

DapClient::DapClient(quint16 port, QObject *parent) : QObject(parent), m_socket(new QTcpSocket(this)), m_port(port)
{
    m_device = m_socket;
    connect(m_socket, &QTcpSocket::readyRead, this, &DapClient::read);
    connect(m_socket, &QTcpSocket::connected, this, [this] {
        m_open = true;
        emit opened();
    });
    connect(m_socket, &QTcpSocket::errorOccurred, this, [this] {
        if (!m_open && ++m_tries < 150)
            QTimer::singleShot(100, this, &DapClient::connectToPort);
        else
            emit closed();
    });
    connectToPort();
}

void DapClient::connectToPort()
{
    m_socket->abort();
    m_socket->connectToHost(QStringLiteral("127.0.0.1"), m_port);
}

void DapClient::request(const QString &command, const QJsonObject &arguments, Callback callback)
{
    const int id = m_next++;
    if (callback)
        m_pending.insert(id, std::move(callback));
    send({{QStringLiteral("seq"), id}, {QStringLiteral("type"), QStringLiteral("request")},
          {QStringLiteral("command"), command}, {QStringLiteral("arguments"), arguments}});
}

void DapClient::flush()
{
    if (m_device && m_open)
        m_device->waitForBytesWritten(300);
}

void DapClient::respond(const QJsonObject &request, bool ok, const QJsonObject &body)
{
    send({{QStringLiteral("seq"), m_next++}, {QStringLiteral("type"), QStringLiteral("response")},
          {QStringLiteral("request_seq"), request[u"seq"]}, {QStringLiteral("command"), request[u"command"]},
          {QStringLiteral("success"), ok}, {QStringLiteral("body"), body}});
}

void DapClient::send(QJsonObject message)
{
    if (!m_device || !m_open)
        return;
    const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    qCDebug(lcDebugger).noquote() << "->" << body;
    m_device->write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
}

void DapClient::read()
{
    // A callback may delete this.
    const QPointer<DapClient> alive(this);
    m_buffer += m_device->readAll();
    QByteArray body;
    while (alive && Lsp::takeMessage(m_buffer, &body)) {
        qCDebug(lcDebugger).noquote() << "<-" << body.first(qMin<qsizetype>(body.size(), 2000));
        const QJsonObject message = QJsonDocument::fromJson(body).object();
        const QString type = message[u"type"].toString();
        if (type == u"event") {
            emit eventReceived(message[u"event"].toString(), message[u"body"].toObject());
        } else if (type == u"request") {
            emit requested(message);
        } else if (const Callback callback = m_pending.take(message[u"request_seq"].toInt())) {
            const QString details = message[u"body"][u"error"][u"format"].toString();
            const QJsonObject values = message[u"body"][u"error"][u"variables"].toObject();
            QString text = details.isEmpty() ? message[u"message"].toString() : details;
            for (auto it = values.begin(); it != values.end(); ++it)
                text.replace(u'{' + it.key() + u'}', it->toString());
            const bool ok = message[u"success"].toBool();
            callback(ok, message[u"body"].toObject(), ok ? QString() : text);
        }
    }
}
