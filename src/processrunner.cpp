#include "processrunner.h"

#include "tools.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

void endProcesses(QObject *owner)
{
    for (QProcess *process : owner->findChildren<QProcess *>(Qt::FindDirectChildrenOnly)) {
        process->disconnect();
        process->kill();
        process->waitForFinished(1000);
    }
}

ProcessRunner::ProcessRunner(QObject *parent) : QObject(parent), m_decoder(QStringDecoder::Utf8)
{
    m_process.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_UNIX
    // Its own process group, so that children such as node or a Flutter app can be ended too.
    m_process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
    connect(&m_process, &QProcess::started, this, [this] { m_pid = m_process.processId(); });
    connect(&m_process, &QProcess::readyRead, this, [this] {
        QString text = m_partial + QString(m_decoder(m_process.readAll()));
        // Hold back a color code or \r that continues in the next piece.
        static const QRegularExpression unfinished(QStringLiteral("(\\x1b(\\[[0-9;?]*)?|\\r)$"));
        const auto m = unfinished.match(text);
        m_partial = m.captured();
        text.chop(m_partial.size());
        if (const QString cleaned = clean(text); !cleaned.isEmpty())
            emit output(cleaned);
    });
    connect(&m_process, &QProcess::finished, this, [this](int code) {
        const bool stopped = m_stopping;
        if (stopped)
            end(true); // whatever is left of the group
        m_pid = 0;
        m_stopping = false;
        emit finished(code, stopped);
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            emit output(m_process.errorString() + u'\n');
            emit finished(-1, false);
        }
    });
}

ProcessRunner::~ProcessRunner()
{
    m_process.disconnect(this);
    if (isRunning()) {
        end(true);
        m_process.waitForFinished(2000);
    }
}

QString ProcessRunner::start(const QString &program, const QStringList &arguments, const QString &folder,
                             const QMap<QString, QString> &environment)
{
    if (isRunning())
        return tr("Another program is still running.");
    const QString path = Tools::find(program, folder);
    if (path.isEmpty())
        return tr("%1 was not found.").arg(program) + u' '
            + (Tools::hint(program).isEmpty() ? tr("Is it installed? You can choose its folder in Preferences > Programs.")
                                              : Tools::hint(program));
    if (!QFileInfo(folder).isDir())
        return tr("The folder %1 does not exist.").arg(folder);
    m_partial.clear();
    m_decoder.resetState();
    m_stopping = false;
    QProcessEnvironment all = Tools::environment();
    for (auto it = environment.begin(); it != environment.end(); ++it)
        all.insert(it.key(), it.value());
    m_process.setProcessEnvironment(all);
    m_process.setWorkingDirectory(folder);
    m_process.start(path, arguments);
    return {};
}

void ProcessRunner::stop()
{
    if (!isRunning() || m_stopping)
        return;
    m_stopping = true;
    end(false);
    QTimer::singleShot(3000, this, [this, pid = m_pid] {
        if (isRunning() && m_stopping && m_pid == pid)
            end(true);
    });
}

void ProcessRunner::end(bool force)
{
    if (m_pid <= 0)
        return;
#ifdef Q_OS_UNIX
    ::kill(-pid_t(m_pid), force ? SIGKILL : SIGTERM);
#else
    Q_UNUSED(force)
    // Windows has no gentle way to end a console program and its children.
    QProcess::execute(QStringLiteral("taskkill"),
                      {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"), QString::number(m_pid)});
#endif
}

QString ProcessRunner::clean(QString text)
{
    static const QRegularExpression codes(QStringLiteral("\\x1b(\\[[0-9;?]*[ -/]*[@-~]|\\][^\\x07\\x1b]*(\\x07|\\x1b\\\\)|[@-Z\\\\^_])"));
    // A lone \r rewrites the line, as progress bars do; keep only the last version.
    static const QRegularExpression rewritten(QStringLiteral("[^\\n\\r]*\\r(?!\\n)"));
    text.remove(codes);
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.remove(rewritten);
    return text;
}
