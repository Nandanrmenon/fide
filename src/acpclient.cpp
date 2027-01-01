#include "acpclient.h"

#include "tools.h"

#include <QJsonDocument>

#ifdef Q_OS_UNIX
#include <csignal>
#endif

AcpClient::AcpClient(QObject *parent) : QObject(parent)
{
#ifdef Q_OS_UNIX
    // npx starts the agent in turn, so that all of them have to be ended.
    m_process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
    connect(&m_process, &QProcess::started, this, [this] { m_pid = m_process.processId(); });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &AcpClient::read);
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] { m_log = (m_log + m_process.readAllStandardError()).right(4000); });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            end(m_process.errorString());
    });
    connect(&m_process, &QProcess::finished, this, [this](int code) { end(tr("The agent ended (exit code %1).").arg(code)); });
}

AcpClient::~AcpClient()
{
    m_process.disconnect(this);
    if (m_process.state() == QProcess::NotRunning)
        return;
    m_process.closeWriteChannel();
#ifdef Q_OS_UNIX
    if (m_pid > 0)
        ::kill(-pid_t(m_pid), SIGTERM);
#else
    QProcess::execute(QStringLiteral("taskkill"), {QStringLiteral("/PID"), QString::number(m_pid), QStringLiteral("/T"), QStringLiteral("/F")});
#endif
    if (!m_process.waitForFinished(700)) {
#ifdef Q_OS_UNIX
        if (m_pid > 0)
            ::kill(-pid_t(m_pid), SIGKILL);
#endif
        m_process.kill();
        m_process.waitForFinished(700);
    }
}

void AcpClient::start(const QStringList &command, const QHash<QString, QString> &variables, const QString &folder)
{
    QProcessEnvironment environment = Tools::environment();
    for (auto it = variables.begin(); it != variables.end(); ++it)
        environment.insert(it.key(), it.value());
    m_process.setProcessEnvironment(environment);
    m_process.setWorkingDirectory(folder);
    m_process.start(command.first(), command.mid(1));
}

void AcpClient::request(const QString &method, const QJsonObject &params, Callback callback)
{
    const int id = m_nextId++;
    m_pending[id] = std::move(callback);
    send({{QStringLiteral("id"), id}, {QStringLiteral("method"), method}, {QStringLiteral("params"), params}});
}

void AcpClient::notify(const QString &method, const QJsonObject &params)
{
    send({{QStringLiteral("method"), method}, {QStringLiteral("params"), params}});
}

void AcpClient::answer(const QJsonValue &id, const QJsonObject &result)
{
    send({{QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
}

void AcpClient::refuse(const QJsonValue &id, int code, const QString &message)
{
    send({{QStringLiteral("id"), id}, {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}});
}

QString AcpClient::log() const
{
    return QString::fromUtf8(m_log).trimmed();
}

void AcpClient::send(QJsonObject message)
{
    if (m_ended)
        return;
    message[u"jsonrpc"] = QStringLiteral("2.0");
    m_process.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void AcpClient::read()
{
    m_buffer += m_process.readAllStandardOutput();
    const QPointer<AcpClient> alive(this); // whoever gets a message may end this
    for (qsizetype end; alive && (end = m_buffer.indexOf('\n')) >= 0;) {
        const QByteArray line = m_buffer.first(end);
        m_buffer.remove(0, end + 1);
        const QJsonObject message = QJsonDocument::fromJson(line).object(); // npx may print other things
        const QString method = message[u"method"].toString();
        const QJsonValue id = message[u"id"];
        if (!method.isEmpty() && !id.isUndefined()) {
            emit asked(id, method, message[u"params"].toObject());
        } else if (!method.isEmpty()) {
            emit notified(method, message[u"params"].toObject());
        } else if (const Callback callback = m_pending.take(id.toInt(-1))) {
            if (const QJsonValue error = message[u"error"]; error.isObject()) {
                const Error what{error[u"code"].toInt(), error[u"message"].toString(), error[u"data"][u"reason"].toString()};
                callback({}, &what);
            } else {
                callback(message[u"result"], nullptr);
            }
        }
    }
}

void AcpClient::end(const QString &reason)
{
    if (m_ended)
        return;
    m_ended = true;
    emit ended(reason);
}
