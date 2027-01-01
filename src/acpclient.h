#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>

#include <functional>

// Talks to an agent in the Agent Client Protocol, https://agentclientprotocol.com: one JSON
// message per line, in both directions.
class AcpClient : public QObject
{
    Q_OBJECT

public:
    static constexpr int AuthRequired = -32000;

    struct Error {
        int code = 0;
        QString message;
        QString reason; // for programs; often empty
    };
    // The error is null if it worked.
    using Callback = std::function<void(const QJsonValue &result, const Error *error)>;

    explicit AcpClient(QObject *parent = nullptr);
    ~AcpClient() override;

    void start(const QStringList &command, const QHash<QString, QString> &variables, const QString &folder);
    void request(const QString &method, const QJsonObject &params, Callback callback);
    void notify(const QString &method, const QJsonObject &params);
    void answer(const QJsonValue &id, const QJsonObject &result);
    void refuse(const QJsonValue &id, int code, const QString &message);
    // The end of what it wrote besides the messages.
    QString log() const;

signals:
    void notified(const QString &method, const QJsonObject &params);
    // To be answered, now or later.
    void asked(const QJsonValue &id, const QString &method, const QJsonObject &params);
    // By itself, or because it could not be started. Emitted once, and last.
    void ended(const QString &reason);

private:
    void send(QJsonObject message);
    void read();
    void end(const QString &reason);

    QProcess m_process;
    qint64 m_pid = 0;
    QByteArray m_buffer;
    QByteArray m_log;
    QHash<int, Callback> m_pending;
    int m_nextId = 0;
    bool m_ended = false;
};
