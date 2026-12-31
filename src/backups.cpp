#include "backups.h"

#include "settings.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QUuid>

#include <memory>

namespace {

struct Session {
    QString root; // of all sessions
    QString dir;
    std::unique_ptr<QLockFile> lock; // tells other instances that this one is running
};
Session session;

QString rootDir()
{
    return Settings::dataDir() + QStringLiteral("/backups");
}

// Only made when there is something to keep.
bool startSession()
{
    if (session.lock && session.root == rootDir())
        return true;
    session.root = rootDir();
    session.dir = session.root + u'/' + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!QDir().mkpath(session.dir))
        return false;
    // Nobody else may read them: the files may be private.
    QFile::setPermissions(session.root, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    session.lock = std::make_unique<QLockFile>(session.dir + QStringLiteral("/lock"));
    session.lock->setStaleLockTime(0); // however long it runs
    if (session.lock->tryLock(0))
        return true;
    session.lock.reset();
    return false;
}

QString fileFor(const QString &path)
{
    return session.dir + u'/' + QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1).toHex())
        + QStringLiteral(".json");
}

} // namespace

namespace Backups {

void save(const QString &path, const QString &text, const QByteArray &checksum)
{
    if (!startSession())
        return;
    QSaveFile file(fileFor(path));
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file.write(QJsonDocument(QJsonObject{{QStringLiteral("path"), path},
                                         {QStringLiteral("checksum"), QString::fromLatin1(checksum.toHex())},
                                         {QStringLiteral("text"), text}}).toJson(QJsonDocument::Compact));
    file.commit();
}

void remove(const QString &path)
{
    if (session.lock && session.root == rootDir())
        QFile::remove(fileFor(path));
}

QList<Backup> leftBehind(const std::function<bool(const QString &)> &wanted)
{
    QList<Backup> out;
    const QString root = rootDir();
    const QStringList dirs = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : dirs) {
        const QString dir = root + u'/' + name;
        if (session.lock && dir == session.dir)
            continue;
        QLockFile lock(dir + QStringLiteral("/lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0))
            continue; // that one is still running
        const QStringList files = QDir(dir).entryList({QStringLiteral("*.json")}, QDir::Files);
        for (const QString &file : files) {
            QFile in(dir + u'/' + file);
            if (!in.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject json = QJsonDocument::fromJson(in.readAll()).object();
            const QString path = json[u"path"].toString();
            if (!path.isEmpty() && wanted(path))
                out << Backup{in.fileName(), path, json[u"text"].toString(),
                              QByteArray::fromHex(json[u"checksum"].toString().toLatin1())};
        }
        lock.unlock();
        if (files.isEmpty())
            QDir().rmdir(dir);
    }
    return out;
}

void discard(const Backup &backup)
{
    QFile::remove(backup.file);
    QDir().rmdir(QFileInfo(backup.file).path()); // does nothing while others are in it
}

void crashForTesting()
{
    session = {};
}

} // namespace Backups
