#include "browsermodule.h"

#include <QCoreApplication>
#include <QDir>
#include <QPluginLoader>

BrowserModule *BrowserModule::load()
{
    static BrowserModule *module = [] {
        const QDir program(QCoreApplication::applicationDirPath());
        // Next to the program, in a Linux installation, and in a macOS bundle.
        for (const char *folder : {".", "../lib/fide", "../lib64/fide", "../PlugIns/fide"}) {
            const QDir dir(program.filePath(QString::fromLatin1(folder)));
            const QStringList files = dir.entryList({QStringLiteral("*fide_browser.*")}, QDir::Files);
            for (const QString &file : files) {
                if (!QLibrary::isLibrary(file))
                    continue;
                QPluginLoader loader(dir.absoluteFilePath(file));
                if (auto *found = qobject_cast<BrowserModule *>(loader.instance()))
                    return found;
                qWarning("%s", qPrintable(loader.errorString()));
            }
        }
        return static_cast<BrowserModule *>(nullptr);
    }();
    return module;
}
