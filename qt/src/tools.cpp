#include "tools.h"

#include "fluttersdk.h"
#include "settings.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QVersionNumber>

namespace {

QStringList extraFolders()
{
    const QString home = QDir::homePath();
    QStringList folders = {home + QStringLiteral("/.cargo/bin"), home + QStringLiteral("/go/bin"),
                           home + QStringLiteral("/.local/bin"), home + QStringLiteral("/.dotnet/tools"),
                           home + QStringLiteral("/.bun/bin"), home + QStringLiteral("/.deno/bin")};
#ifdef Q_OS_MACOS
    folders << QStringLiteral("/opt/homebrew/bin") << QStringLiteral("/usr/local/bin");
#endif
#ifndef Q_OS_WIN
    // The newest Node.js installed with nvm.
    const QDir nvm(home + QStringLiteral("/.nvm/versions/node"));
    QStringList versions = nvm.entryList({QStringLiteral("v*")}, QDir::Dirs);
    std::sort(versions.begin(), versions.end(), [](const QString &a, const QString &b) {
        return QVersionNumber::fromString(a.mid(1)) > QVersionNumber::fromString(b.mid(1));
    });
    if (!versions.isEmpty())
        folders << nvm.filePath(versions.first() + QStringLiteral("/bin"));
#endif
    return folders;
}

} // namespace

namespace Tools {

QString find(const QString &program, const QString &folder)
{
    if (program.isEmpty())
        return {};
    if (program.contains(u'/') || program.contains(u'\\')) {
        const QFileInfo info(QDir(folder.isEmpty() ? QDir::currentPath() : folder), program);
        return info.isFile() && info.isExecutable() ? info.absoluteFilePath() : QString();
    }
    if (program == u"flutter")
        return FlutterSdk::findFlutter();
    if (program == u"dart")
        return FlutterSdk::findDart();
    if (program == u"python") {
        // The project's own environment, then whatever the system calls it.
        for (const char *name : {".venv/bin/python", "venv/bin/python", ".venv/Scripts/python.exe", "venv/Scripts/python.exe"})
            if (const QFileInfo info(QDir(folder), QString::fromLatin1(name)); !folder.isEmpty() && info.isExecutable())
                return info.absoluteFilePath(); // not resolved: the link itself selects the environment
#ifndef Q_OS_WIN
        return find(QStringLiteral("python3"));
#endif
    }
    const QString found = QStandardPaths::findExecutable(program);
    return found.isEmpty() ? QStandardPaths::findExecutable(program, extraFolders()) : found;
}

QProcessEnvironment environment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QStringList path = env.value(QStringLiteral("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts);
    QStringList extra = extraFolders();
    if (const QString flutter = FlutterSdk::findFlutter(); !flutter.isEmpty())
        extra << QFileInfo(flutter).path();
    for (const QString &folder : std::as_const(extra))
        if (QFileInfo(folder).isDir() && !path.contains(folder))
            path << QDir::toNativeSeparators(folder);
    env.insert(QStringLiteral("PATH"), path.join(QDir::listSeparator()));
    env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1")); // show output as it is printed
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")); // nobody could answer
    if (const QString chrome = Settings::config()[u"chromePath"].toString(); !chrome.isEmpty())
        env.insert(QStringLiteral("CHROME_EXECUTABLE"), chrome);
    return env;
}

} // namespace Tools
