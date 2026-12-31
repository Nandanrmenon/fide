#include "managedservers.h"

#include "plugins.h"
#include "processrunner.h"
#include "settings.h"
#include "tools.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>

#include <functional>
#include <memory>

namespace {

// Written last, so that an installation that was interrupted does not count.
const QString kMarker = QStringLiteral("/.fide-installed");

// "linux-x86_64", "macos-arm64" and so on.
QString platform()
{
#if defined(Q_OS_WIN)
    const QString system = QStringLiteral("windows-");
#elif defined(Q_OS_MACOS)
    const QString system = QStringLiteral("macos-");
#else
    const QString system = QStringLiteral("linux-");
#endif
    return system + QSysInfo::currentCpuArchitecture();
}

// A pattern for the name of a GitHub release file, or an object with "url" and "sha256".
QJsonValue fileFor(const ServerInfo &server)
{
    const QJsonObject files = server.managed[u"files"].toObject();
    const QJsonValue own = files[platform()];
    return own.isUndefined() ? files[u"any"] : own;
}

QStringList strings(const QJsonValue &value)
{
    return QVariant(value.toArray().toVariantList()).toStringList();
}

QString findIn(const QString &folder, const QString &program)
{
    // Where npm, pip and the like put programs, and where they are in archives.
    QStringList places = {folder + QStringLiteral("/bin"), folder + QStringLiteral("/node_modules/.bin"),
                          folder + QStringLiteral("/Scripts"), folder};
    for (const QString &name : QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        places << folder + u'/' + name + QStringLiteral("/bin") << folder + u'/' + name;
    return QStandardPaths::findExecutable(program, places);
}

QStringList commandIn(const QString &folder, QStringList command)
{
    const QString dir = QStringLiteral("${dir}");
    if (command.isEmpty())
        return {};
    if (!command.join(u' ').contains(dir)) {
        command[0] = findIn(folder, command[0]);
        return command[0].isEmpty() ? QStringList() : command;
    }
    for (QString &word : command)
        if (word.contains(dir) && !QFileInfo::exists(word.replace(dir, folder)))
            return {};
    command[0] = Tools::find(command[0]);
    return command[0].isEmpty() ? QStringList() : command;
}

QMap<QString, QString> environmentOf(const ServerInfo &server)
{
    QMap<QString, QString> out;
    const QJsonObject values = server.managed[u"environment"].toObject();
    for (auto it = values.begin(); it != values.end(); ++it)
        out[it.key()] = it->toString().replace(QStringLiteral("${dir}"),
                                              QDir::toNativeSeparators(ManagedServers::folder(server)));
    return out;
}

} // namespace

// One installation: runs the commands, or downloads, checks and unpacks a file.
class ServerInstall : public QObject
{
    Q_OBJECT

public:
    ServerInstall(const ServerInfo &server, QNetworkAccessManager *network, QObject *parent)
        : QObject(parent), m_server(server), m_network(network), m_folder(ManagedServers::folder(server)),
          m_lock(m_folder + QStringLiteral(".lock")), m_hash(QCryptographicHash::Sha256)
    {
        m_lock.setStaleLockTime(0); // it may take long; a lock whose program is gone is still noticed
        connect(m_runner.get(), &ProcessRunner::output, this, [this](const QString &text) { m_output = (m_output + text).right(4000); });
        connect(m_runner.get(), &ProcessRunner::finished, this, [this](int code) {
            if (code == 0)
                next();
            else
                end(tr("%1 failed (exit code %2).").arg(m_running).arg(code) + QStringLiteral("\n\n") + lastLines());
        });
    }

    ~ServerInstall() override
    {
        m_runner.reset(); // ends its program, which must not write to the folder any more
        if (m_reply) {
            m_reply->disconnect(this);
            m_reply->abort();
            m_reply->deleteLater();
        }
        m_file.close();
        if (!m_installed && m_lock.isLocked())
            QDir(m_folder).removeRecursively();
    }

    void start()
    {
        QDir().mkpath(QFileInfo(m_folder).path());
        if (!m_lock.tryLock(0))
            return end(tr("Another Fide is installing it, or %1 cannot be written to.")
                           .arg(QDir::toNativeSeparators(QFileInfo(m_folder).path())));
        for (const QString &program : strings(m_server.managed[u"needs"]))
            if (Tools::find(program).isEmpty())
                return end(tr("This needs %1, which was not found.").arg(program) + u' '
                           + (Tools::hint(program).isEmpty() ? tr("You can choose its folder in Preferences > Programs.")
                                                             : Tools::hint(program)));
        if (!QDir(m_folder).removeRecursively() || !QDir().mkpath(m_folder))
            return end(tr("The folder %1 cannot be written to.").arg(QDir::toNativeSeparators(m_folder)));
        setProgress(tr("Installing…"));
        for (const QString &command : strings(m_server.managed[u"commands"]))
            m_commands << QProcess::splitCommand(command);
        const QJsonValue file = fileFor(m_server);
        if (!m_commands.isEmpty())
            next();
        else if (file.isObject())
            download(QUrl(file[u"url"].toString()), file[u"sha256"].toString());
        else
            findRelease(file.toString());
    }

    void cancel()
    {
        end({});
    }

    const ServerInfo &server() const { return m_server; }
    QString progress() const { return m_progress; }

signals:
    void progressChanged();
    void finished(const QString &error);

private:
    void setProgress(const QString &text)
    {
        if (m_progress == text)
            return;
        m_progress = text;
        emit progressChanged();
    }

    QString lastLines() const
    {
        return m_output.trimmed().split(u'\n').mid(qMax(0, int(m_output.trimmed().count(u'\n')) - 11)).join(u'\n');
    }

    // Reports the end once. The receiver deletes this object.
    void end(const QString &error)
    {
        if (m_ended)
            return;
        m_ended = true;
        m_runner->disconnect(this);
        emit finished(error);
    }

    void next()
    {
        if (m_commands.isEmpty())
            return check();
        QStringList command = m_commands.takeFirst();
        m_running = command.join(u' ');
        for (QString &word : command)
            word.replace(QStringLiteral("${dir}"), QDir::toNativeSeparators(m_folder));
        // An earlier command may have installed it, such as the Python of a virtual environment.
        const QString own = command.first().contains(u'/') ? QString() : findIn(m_folder, command.first());
        run(own.isEmpty() ? command.first() : own, command.mid(1));
    }

    void run(const QString &program, const QStringList &arguments)
    {
        m_output.clear();
        if (const QString error = m_runner->start(program, arguments, m_folder, environmentOf(m_server)); !error.isEmpty())
            end(error);
    }

    void check()
    {
        if (m_file.exists())
            m_file.remove(); // the archive
        for (const QStringList &command : m_server.commands) {
            if (commandIn(m_folder, command).isEmpty())
                continue;
            QFile marker(m_folder + kMarker);
            m_installed = marker.open(QIODevice::WriteOnly) && marker.write(ManagedServers::source(m_server).toUtf8()) > 0;
            return end(m_installed ? QString() : marker.errorString());
        }
        end(tr("It was installed, but %1 is not in it.").arg(m_server.commands.value(0).value(0)));
    }

    void get(const QUrl &url, const std::function<void()> &done)
    {
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
        request.setTransferTimeout(60000); // without any data
        m_reply = m_network->get(request);
        connect(m_reply, &QNetworkReply::finished, this, [this, done] {
            m_reply->deleteLater();
            if (m_reply->error() != QNetworkReply::NoError)
                return end(tr("The download failed: %1").arg(m_reply->errorString()));
            done();
        });
    }

    void findRelease(const QString &pattern)
    {
        const QString repository = m_server.managed[u"github"].toString();
        get(QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(repository)), [this, pattern, repository] {
            const QRegularExpression name = QRegularExpression::fromWildcard(pattern, Qt::CaseSensitive);
            const QJsonObject release = QJsonDocument::fromJson(m_reply->readAll()).object();
            for (const QJsonValue &asset : release[u"assets"].toArray()) {
                if (!name.match(asset[u"name"].toString()).hasMatch())
                    continue;
                const QString digest = asset[u"digest"].toString();
                return download(QUrl(asset[u"browser_download_url"].toString()),
                                digest.startsWith(u"sha256:") ? digest.mid(7) : QString());
            }
            end(tr("The newest release of %1 has no file for this system.").arg(repository));
        });
    }

    void download(const QUrl &url, const QString &sha256)
    {
        if (sha256.size() != 64)
            return end(tr("There is no checksum for %1, so it was not downloaded.").arg(url.toString()));
        // A single compressed program gets the name of the command.
        const QString path = url.path();
        m_single = path.endsWith(u".gz") && !path.endsWith(u".tar.gz");
        m_file.setFileName(m_folder + u'/' + (m_single ? m_server.commands.value(0).value(0) + QStringLiteral(".gz")
                                                       : QStringLiteral("download.archive")));
        if (!m_file.open(QIODevice::WriteOnly))
            return end(m_file.errorString());
        get(url, [this, sha256] {
            if (!save())
                return;
            m_file.close();
            if (QString::fromLatin1(m_hash.result().toHex()).compare(sha256, Qt::CaseInsensitive) != 0)
                return end(tr("The downloaded file does not have the expected checksum, so it was not installed."));
            unpack();
        });
        connect(m_reply, &QNetworkReply::readyRead, this, &ServerInstall::save);
        connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
            const auto megabytes = [](qint64 bytes) { return QString::number((bytes + 500000) / 1000000); };
            if (total > 0)
                setProgress(tr("Downloading, %1 of %2 MB").arg(megabytes(received), megabytes(total)));
        });
    }

    bool save()
    {
        const QByteArray bytes = m_reply->readAll();
        m_hash.addData(bytes);
        if (m_file.write(bytes) == bytes.size())
            return true;
        end(m_file.errorString());
        return false;
    }

    void unpack()
    {
        setProgress(tr("Unpacking…"));
        const QString archive = m_file.fileName();
        QFile file(archive);
        [[maybe_unused]] const bool zip = file.open(QIODevice::ReadOnly) && file.read(4) == QByteArray("PK\x03\x04", 4);
        file.close();
        m_running = tr("Unpacking");
        m_commands.clear();
        if (m_single) {
            // gzip gives the program the permissions of the archive.
            QFile::setPermissions(archive, QFile::permissions(archive) | QFile::ExeOwner);
            return run(QStringLiteral("gzip"), {QStringLiteral("-df"), archive});
        }
#ifdef Q_OS_WIN
        // The one of Windows, which also reads .zip. Git brings one that does not.
        run(QDir::fromNativeSeparators(qEnvironmentVariable("SystemRoot")) + QStringLiteral("/System32/tar.exe"),
            {QStringLiteral("-xf"), archive});
#else
        if (zip && !Tools::find(QStringLiteral("unzip")).isEmpty())
            run(QStringLiteral("unzip"), {QStringLiteral("-q"), archive});
        else if (zip && !Tools::find(QStringLiteral("bsdtar")).isEmpty())
            run(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), archive});
        else if (zip)
            end(tr("This needs unzip, which was not found."));
        else
            run(QStringLiteral("tar"), {QStringLiteral("-xf"), archive});
#endif
    }

    const ServerInfo m_server;
    QNetworkAccessManager *m_network;
    const QString m_folder;
    QLockFile m_lock;
    QList<QStringList> m_commands; // still to be run
    QString m_running;
    QString m_output;
    QString m_progress;
    QPointer<QNetworkReply> m_reply;
    QCryptographicHash m_hash;
    QFile m_file;
    bool m_single = false;
    bool m_ended = false;
    bool m_installed = false;
    std::unique_ptr<ProcessRunner> m_runner = std::make_unique<ProcessRunner>();
};

ManagedServers *ManagedServers::instance()
{
    static QPointer<ManagedServers> instance;
    if (!instance)
        instance = new ManagedServers(QCoreApplication::instance());
    return instance;
}

ManagedServers::ManagedServers(QObject *parent) : QObject(parent), m_network(new QNetworkAccessManager(this)) {}

ManagedServers::~ManagedServers()
{
    qDeleteAll(m_installs);
}

QString ManagedServers::folder(const ServerInfo &server)
{
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_-]*$"));
    const QString name = server.managed[u"folder"].toString(server.key);
    return valid.match(name).hasMatch() ? Settings::dataDir() + QStringLiteral("/servers/") + name : QString();
}

bool ManagedServers::available(const ServerInfo &server)
{
    return !folder(server).isEmpty() && (server.managed.contains(u"commands") || !fileFor(server).isUndefined());
}

bool ManagedServers::isInstalled(const ServerInfo &server)
{
    return !folder(server).isEmpty() && QFileInfo::exists(folder(server) + kMarker);
}

QStringList ManagedServers::find(const ServerInfo &server, const QStringList &command)
{
    return isInstalled(server) ? commandIn(folder(server), command) : QStringList();
}

QMap<QString, QString> ManagedServers::environment(const QString &program)
{
    for (const ServerInfo &server : Languages::servers())
        if (isInstalled(server) && program.startsWith(folder(server) + u'/'))
            return environmentOf(server);
    return {};
}

QString ManagedServers::source(const ServerInfo &server)
{
    if (server.managed.contains(u"commands"))
        return strings(server.managed[u"commands"]).join(u'\n');
    const QJsonValue file = fileFor(server);
    return file.isObject() ? file[u"url"].toString()
                           : QStringLiteral("https://github.com/%1/releases").arg(server.managed[u"github"].toString());
}

void ManagedServers::install(const ServerInfo &server)
{
    if (isInstalling(server) || !available(server))
        return;
    const QString key = folder(server);
    auto *job = new ServerInstall(server, m_network, this);
    m_installs[key] = job;
    connect(job, &ServerInstall::progressChanged, this, &ManagedServers::progressChanged);
    // Later, because the job may still be doing something when it says so.
    connect(job, &ServerInstall::finished, this, [this, key, server, job](const QString &error) {
        if (m_installs.value(key) != job)
            return;
        m_installs.remove(key);
        delete job;
        emit finished(server, error);
    }, Qt::QueuedConnection);
    job->start();
}

bool ManagedServers::isInstalling(const ServerInfo &server) const
{
    return m_installs.contains(folder(server));
}

QString ManagedServers::progress(const ServerInfo &server) const
{
    const ServerInstall *job = m_installs.value(folder(server));
    return job ? job->progress() : QString();
}

void ManagedServers::cancel(const ServerInfo &server)
{
    if (ServerInstall *job = m_installs.value(folder(server)))
        job->cancel();
}

QString ManagedServers::remove(const ServerInfo &server)
{
    if (isInstalling(server) || !isInstalled(server))
        return {};
    // Renamed first: Windows refuses that as a whole while the server is running, so it is
    // either there or gone, never half.
    const QString path = folder(server);
    const QString old = path + QStringLiteral(".removed");
    QDir(old).removeRecursively();
    if (!QDir().rename(path, old))
        return tr("The folder %1 is in use. Close the projects that use this language and try again.")
            .arg(QDir::toNativeSeparators(path));
    QDir(old).removeRecursively();
    return {};
}

#include "managedservers.moc"
