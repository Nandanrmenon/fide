#include "updates.h"

#include "settings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QVersionNumber>

namespace {

const QString kState = QStringLiteral("updates");

QJsonObject state()
{
    return Settings::pluginState()[kState].toObject();
}

void set(const QString &key, const QJsonValue &value)
{
    QJsonObject all = state();
    all[key] = value;
    Settings::setPluginState(kState, all);
}

#if defined(Q_OS_WIN)
const QString kSystem = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
const QString kSystem = QStringLiteral("macos");
#else
const QString kSystem; // packages
#endif

// The folder Fide.app on macOS, or an empty string.
QString ownApp()
{
    if (!Updates::appForTesting.isEmpty())
        return Updates::appForTesting;
    const QString app = QDir::cleanPath(QCoreApplication::applicationDirPath() + QStringLiteral("/../.."));
    return app.endsWith(u".app") ? app : QString();
}

} // namespace

Updates *Updates::instance()
{
    static QPointer<Updates> instance;
    if (!instance)
        instance = new Updates(QCoreApplication::instance());
    return instance;
}

Updates::~Updates()
{
    if (m_reply)
        m_reply->disconnect(this);
    if (m_unpack) { // it has to let go of the disk image
        m_unpack->disconnect(this);
        m_unpack->waitForFinished(20000);
    }
    m_file.close();
}

bool Updates::isEnabled()
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return ::state()[u"enabled"].toBool(true);
#else
    return ::state()[u"enabled"].toBool(false);
#endif
}

void Updates::setEnabled(bool on)
{
    set(QStringLiteral("enabled"), on);
    if (on)
        instance()->check();
    emit instance()->changed();
}

QString Updates::versionIn(const QByteArray &answer)
{
    static const QRegularExpression tag(QStringLiteral("^(\\d+(\\.\\d+){1,3})$"));
    return tag.match(QJsonDocument::fromJson(answer)[u"version"].toString()).captured(1);
}

QString Updates::checksumIn(const QByteArray &answer, const QString &system)
{
    static const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
    return sha256.match(QJsonDocument::fromJson(answer)[u"sha256"][system].toString()).captured();
}

QString Updates::available()
{
    const QString latest = ::state()[u"latest"].toString(), own = QCoreApplication::applicationVersion();
    const bool newer = !own.isEmpty() && QVersionNumber::fromString(latest) > QVersionNumber::fromString(own);
    return isEnabled() && newer && latest != ::state()[u"skipped"].toString() ? latest : QString();
}

void Updates::skip(const QString &version)
{
    set(QStringLiteral("skipped"), version);
    emit instance()->changed();
}

QString Updates::page()
{
    return QStringLiteral("https://fide.blatfiron.com/");
}

QString Updates::notesPage(const QString &version)
{
    return QStringLiteral("https://github.com/Nandanrmenon/fide/releases/tag/v") + version;
}

void Updates::check()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch(), last = ::state()[u"checked"].toInteger();
    if (m_busy || !isEnabled() || QCoreApplication::applicationVersion().isEmpty() || (now >= last && now - last < 24 * 60 * 60))
        return;
    m_busy = true;
    auto *network = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(QStringLiteral("https://fide.blatfiron.com/latest.json")));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
    request.setTransferTimeout(30000);
    QNetworkReply *reply = network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, network, reply] {
        m_busy = false;
        network->deleteLater(); // and the reply with it
        // Without a connection it is tried again when the next window opens.
        const QByteArray answer = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
        const QString version = versionIn(answer);
        if (version.isEmpty())
            return;
        set(QStringLiteral("checked"), QDateTime::currentSecsSinceEpoch());
        set(QStringLiteral("latest"), version);
        set(QStringLiteral("sha256"), checksumIn(answer, kSystem));
        emit changed();
    });
}

// ---- Installing it ----

bool Updates::canInstall()
{
    if (::state()[u"sha256"].toString().isEmpty())
        return false;
#if defined(Q_OS_WIN)
    // Only the installer puts this there.
    return QFileInfo::exists(QCoreApplication::applicationDirPath() + QStringLiteral("/unins000.exe"));
#elif defined(Q_OS_MACOS)
    // macOS runs an app that was not moved to Applications from a folder that cannot be changed.
    const QString app = ownApp();
    return !app.isEmpty() && !app.contains(u"/AppTranslocation/") && QFileInfo(QFileInfo(app).path()).isWritable();
#else
    return false;
#endif
}

void Updates::setState(State state, const QString &error)
{
    m_state = state;
    m_error = error;
    if (state == Idle) {
        m_file.close();
        m_folder.reset(); // and what is in it
    }
    emit changed();
}

void Updates::download()
{
    const QString version = available();
    if (version.isEmpty() || !canInstall())
        return;
    // The file is from GitHub and its checksum from the website, so changing one of them is not enough to trick users.
    const QString file = kSystem == u"windows" ? QStringLiteral("fide-%1-windows-x64-setup.exe") : QStringLiteral("fide-%1-macos.dmg");
    download(QUrl(QStringLiteral("https://github.com/Nandanrmenon/fide/releases/download/v%1/").arg(version) + file.arg(version)),
             ::state()[u"sha256"].toString());
}

void Updates::download(const QUrl &url, const QString &sha256)
{
    if (m_state != Idle)
        return;
    // On macOS it is next to the app, because only within a disk the two can change places at once.
    const QString parent = kSystem == u"macos" ? QFileInfo(ownApp()).path() + QStringLiteral("/.") : QDir::tempPath() + u'/';
    m_folder = std::make_unique<QTemporaryDir>(parent + QStringLiteral("fide-update-XXXXXX"));
    m_file.setFileName(m_folder->filePath(url.fileName()));
    if (!m_folder->isValid())
        return setState(Idle, m_folder->errorString());
    if (!m_file.open(QIODevice::WriteOnly))
        return setState(Idle, m_file.errorString());
    m_hash.reset();
    m_progress.clear();

    auto *network = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
    request.setTransferTimeout(60000); // without any data
    m_reply = network->get(request);
    connect(m_reply, &QObject::destroyed, network, &QObject::deleteLater);
    connect(m_reply, &QNetworkReply::readyRead, this, &Updates::save);
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        const auto megabytes = [](qint64 bytes) { return QString::number((bytes + 500000) / 1000000); };
        const QString progress = total > 0 ? tr("%1 of %2 MB").arg(megabytes(received), megabytes(total)) : QString();
        if (m_state == Downloading && progress != m_progress) {
            m_progress = progress;
            emit changed();
        }
    });
    connect(m_reply, &QNetworkReply::finished, this, [this, sha256] {
        m_reply->deleteLater();
        if (m_reply->error() != QNetworkReply::NoError)
            return setState(Idle, tr("The download failed: %1").arg(m_reply->errorString()));
        if (!save())
            return;
        const bool written = m_file.flush();
        m_file.close();
        if (!written)
            return setState(Idle, m_file.errorString());
        if (sha256.isEmpty() || QString::fromLatin1(m_hash.result().toHex()) != sha256)
            return setState(Idle, tr("The downloaded file does not have the expected checksum, so it was not installed."));
        if (kSystem == u"macos")
            unpack();
        else
            setState(Ready);
    });
    setState(Downloading);
}

bool Updates::save()
{
    const QByteArray bytes = m_reply->readAll();
    m_hash.addData(bytes);
    if (m_file.write(bytes) == bytes.size())
        return true;
    const QString error = m_file.errorString();
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    setState(Idle, error);
    return false;
}

// Copies the app out of the disk image while Fide still runs, so that errors can be shown.
void Updates::unpack()
{
    const QString script = QStringLiteral("set -e\n"
                                          "mkdir \"$2\"\n"
                                          "hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint \"$2\" \"$1\"\n"
                                          "trap 'hdiutil detach -quiet -force \"$2\"' EXIT\n"
                                          "ditto \"$2/Fide.app\" \"$3\"\n"
                                          "codesign --verify --deep --strict \"$3\"\n");
    m_unpack = new QProcess(this);
    m_unpack->setProcessChannelMode(QProcess::MergedChannels);
    const auto ended = [this](bool worked, const QString &error) {
        m_unpack->disconnect(this);
        m_unpack->deleteLater();
        if (worked)
            setState(Ready);
        else
            setState(Idle, tr("The new version could not be unpacked: %1").arg(error.trimmed()));
    };
    connect(m_unpack, &QProcess::finished, this, [this, ended](int code, QProcess::ExitStatus status) {
        ended(status == QProcess::NormalExit && code == 0, QString::fromLocal8Bit(m_unpack->readAll()));
    });
    connect(m_unpack, &QProcess::errorOccurred, this, [this, ended](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            ended(false, m_unpack->errorString());
    });
    setState(Unpacking);
    m_unpack->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), script, QStringLiteral("sh"), m_file.fileName(),
                                                m_folder->filePath(QStringLiteral("image")), m_folder->filePath(QStringLiteral("Fide.app"))});
}

void Updates::cancel()
{
    if (m_state != Downloading)
        return;
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    setState(Idle);
}

void Updates::installAtExit(const QStringList &projects)
{
    if (m_state != Ready)
        return;
    set(QStringLiteral("projects"), QJsonArray::fromStringList(projects));
    m_install = true;
}

bool Updates::replace(const QString &app, const QString &fresh, const QString &old)
{
    if (!QFileInfo::exists(fresh) || !QDir().rename(app, old))
        return false;
    if (QDir().rename(fresh, app))
        return true;
    QDir().rename(old, app);
    return false;
}

QString Updates::finish()
{
    if (!m_install)
        return {};
    m_install = false;
#if defined(Q_OS_WIN)
    // It knows the folder and the components from the last time, and starts Fide again, see packaging/fide.iss.
    if (!QProcess::startDetached(m_file.fileName(), {QStringLiteral("/SILENT"), QStringLiteral("/NORESTART"), QStringLiteral("/UPDATE=1")}))
        return tr("The installer of the new version could not be started.");
    m_folder->setAutoRemove(false); // it still runs; the next start removes it
    set(QStringLiteral("folder"), m_folder->path());
#elif defined(Q_OS_MACOS)
    const QString app = ownApp();
    if (!replace(app, m_folder->filePath(QStringLiteral("Fide.app")), m_folder->filePath(QStringLiteral("old.app")))) {
        m_folder->setAutoRemove(QFileInfo::exists(app)); // never the only copy
        return tr("macOS did not let Fide replace %1. Download the new version and drag it to Applications.").arg(app);
    }
    if (appForTesting.isEmpty())
        QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-n"), app});
#endif
    return {};
}

QStringList Updates::projectsToOpen()
{
    QJsonObject all = ::state();
    const QStringList projects = QVariant(all[u"projects"].toArray().toVariantList()).toStringList();
    // The installer may still be there when it starts Fide. Then the start after that removes it.
    const QString folder = all[u"folder"].toString();
    const bool removed = folder.isEmpty() || !QFileInfo(folder).fileName().startsWith(u"fide-update-") || !QFileInfo::exists(folder)
                         || QDir(folder).removeRecursively();
    if (!projects.isEmpty() || (removed && !folder.isEmpty())) {
        all.remove(QStringLiteral("projects"));
        if (removed)
            all.remove(QStringLiteral("folder"));
        Settings::setPluginState(kState, all);
    }
    return projects;
}
