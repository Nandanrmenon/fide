#include "projectfiles.h"

#include <QCollator>
#include <QDir>
#include <QLocale>
#include <QSet>

namespace {

// Large generated folders that are never edited by hand.
bool isGenerated(const QFileInfo &folder)
{
    static const QSet<QString> always = {
        QStringLiteral(".git"), QStringLiteral(".hg"), QStringLiteral(".svn"), QStringLiteral(".dart_tool"),
        QStringLiteral("node_modules"), QStringLiteral("build"), QStringLiteral("__pycache__"),
        QStringLiteral(".gradle"), QStringLiteral(".next"), QStringLiteral(".nuxt"), QStringLiteral(".svelte-kit"),
        QStringLiteral(".angular"), QStringLiteral(".mypy_cache"), QStringLiteral(".pytest_cache"),
        QStringLiteral(".ruff_cache"), QStringLiteral(".cache"), QStringLiteral(".zig-cache")};
    const QString name = folder.fileName();
    if (always.contains(name))
        return true;
    const QDir parent = folder.dir();
    if (name == u"target")
        return parent.exists(QStringLiteral("Cargo.toml")) || parent.exists(QStringLiteral("pom.xml"));
    if (name == u"bin" || name == u"obj")
        return !parent.entryList({QStringLiteral("*.csproj"), QStringLiteral("*.fsproj")}, QDir::Files).isEmpty();
    return QFileInfo::exists(folder.filePath() + QStringLiteral("/pyvenv.cfg")); // a Python environment
}

} // namespace

QList<ProjectEntry> projectEntries(const QString &folder)
{
    QList<ProjectEntry> out;
    const QFileInfoList infos = QDir(folder).entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::NoSort);
    for (const QFileInfo &info : infos) {
        if (info.isDir()) {
            // Linked folders can form loops or lead outside the project.
            if (!info.isSymLink() && !info.isJunction() && !isGenerated(info))
                out << ProjectEntry{info.filePath(), info.fileName(), {}, true};
        } else if (info.isFile() && info.fileName() != u".DS_Store") {
            out << ProjectEntry{info.filePath(), info.fileName(), info.suffix().toLower(), false};
        }
    }
    // The "C" locale compares plain characters and ignores the options below.
    QLocale locale = QLocale().collation();
    if (locale.language() == QLocale::C)
        locale = QLocale(QLocale::English);
    QCollator collator(locale);
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(out.begin(), out.end(), [&](const ProjectEntry &a, const ProjectEntry &b) {
        if (a.folder != b.folder)
            return a.folder;
        if (a.suffix != b.suffix)
            return a.suffix < b.suffix;
        return collator.compare(a.name, b.name) < 0;
    });
    return out;
}

QStringList projectFiles(const QString &folder)
{
    QStringList out;
    const QList<ProjectEntry> entries = projectEntries(folder);
    for (const ProjectEntry &entry : entries) {
        if (entry.folder)
            out << projectFiles(entry.path);
        else
            out << entry.path;
    }
    return out;
}

QString pathInProject(const QString &path, const QString &folder)
{
    const auto inside = [&](const QString &root) { return !root.isEmpty() && path.startsWith(root.endsWith(u'/') ? root : root + u'/'); };
    if (path.isEmpty() || folder.isEmpty() || inside(folder))
        return path;
    const QString real = QFileInfo(folder).canonicalFilePath();
    return inside(real) ? QDir(folder).filePath(QDir(real).relativeFilePath(path)) : path;
}
