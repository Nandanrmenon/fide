#include "fluttersdk.h"

#include "settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

#ifdef Q_OS_WIN
const QString kFlutter = QStringLiteral("flutter.bat");
const QString kDart = QStringLiteral("dart.exe");
#else
const QString kFlutter = QStringLiteral("flutter");
const QString kDart = QStringLiteral("dart");
#endif

QString sdkFile()
{
    return Settings::dir() + QStringLiteral("/flutter-sdk");
}

bool isExecutable(const QString &path)
{
    const QFileInfo info(path);
    return info.isFile() && info.isExecutable();
}

QString configured()
{
    QFile file(sdkFile());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QString path = QString::fromUtf8(file.readAll()).trimmed();
    return isExecutable(path) ? path : QString();
}

} // namespace

namespace FlutterSdk {

QString flutterInSdk(const QString &sdk)
{
    const QString path = QDir(sdk).filePath(QStringLiteral("bin/") + kFlutter);
    return isExecutable(path) ? path : QString();
}

QString findFlutter()
{
    if (const QString path = configured(); !path.isEmpty())
        return path;
    if (const QString path = QStandardPaths::findExecutable(QStringLiteral("flutter"));
        !path.isEmpty())
        return path;

    // Apps started from the macOS Dock or a desktop launcher often miss the shell's PATH.
    const QString home = QDir::homePath();
    const QStringList candidates = {
        home + QStringLiteral("/flutter"),
        home + QStringLiteral("/development/flutter"),
        home + QStringLiteral("/develop/flutter"),
        home + QStringLiteral("/fvm/default"),
        home + QStringLiteral("/snap/flutter/common/flutter"),
#ifdef Q_OS_WIN
        QStringLiteral("C:/flutter"),
        QStringLiteral("C:/src/flutter"),
#else
        QStringLiteral("/opt/flutter"),
        QStringLiteral("/usr/local/flutter"),
        QStringLiteral("/opt/homebrew"),
#endif
    };
    for (const QString &sdk : candidates)
        if (const QString path = flutterInSdk(sdk); !path.isEmpty())
            return path;
    return {};
}

QString findDart()
{
    const QString flutter = findFlutter();
    if (!flutter.isEmpty()) {
        // Resolve links such as /usr/bin/flutter -> /opt/flutter/bin/flutter.
        QDir bin = QFileInfo(QFileInfo(flutter).canonicalFilePath()).dir();
        const QString dart = bin.filePath(QStringLiteral("cache/dart-sdk/bin/") + kDart);
        if (isExecutable(dart))
            return dart;
    }
    return QStandardPaths::findExecutable(QStringLiteral("dart"));
}

void saveConfigured(const QString &flutter)
{
    QDir().mkpath(Settings::dir());
    QSaveFile file(sdkFile());
    if (!file.open(QIODevice::WriteOnly) || file.write(flutter.toUtf8()) < 0 || !file.commit())
        qWarning("Could not save the Flutter SDK path: %s", qPrintable(file.errorString()));
}

} // namespace FlutterSdk
