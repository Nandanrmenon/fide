#include "settings.h"

#include "flatstyle.h"
#include "macstyle.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPalette>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleHints>
#include <QUrl>
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#include <QAccessibilityHints>
#endif

namespace {

QString dirOverride;
constexpr int kMaxRecent = 20;

QJsonDocument readJson(const QString &name)
{
    QFile file(Settings::dir() + u'/' + name);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll());
}

void writeJson(const QString &name, const QJsonDocument &doc)
{
    QDir().mkpath(Settings::dir());
    QSaveFile file(Settings::dir() + u'/' + name);
    if (!file.open(QIODevice::WriteOnly) || file.write(doc.toJson(QJsonDocument::Compact)) < 0
        || !file.commit())
        qWarning("Could not save %s: %s", qPrintable(name), qPrintable(file.errorString()));
}

QString toUri(const QString &path)
{
    return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}

QString fromUri(const QString &uri)
{
    return QUrl(uri).toLocalFile();
}

#ifndef Q_OS_MACOS
// Read before Fide changes it, because applyColorScheme() asks for it first.
QString systemStyle()
{
    static const QString name = QApplication::style()->name();
    return name;
}

bool ownStyleByDefault()
{
#ifdef Q_OS_WIN
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    // Fide's colors would replace the ones of a contrast theme.
    if (QGuiApplication::styleHints()->accessibility()->contrastPreference() == Qt::ContrastPreference::HighContrast)
        return false;
#endif
    // Qt has a Fluent style for Windows 11, but only an old one for Windows 10.
    return systemStyle().compare(u"windows11", Qt::CaseInsensitive) != 0;
#else
    return false;
#endif
}
#endif

const QString kConfig = QStringLiteral("config.json");
const QString kPlugins = QStringLiteral("plugins.json");
const QString kRecent = QStringLiteral("recent-projects.json");
const QString kStates = QStringLiteral("workspace-states.json");

} // namespace

namespace Settings {

QString dir()
{
    if (!dirOverride.isEmpty())
        return dirOverride;
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/fide");
}

QString dataDir()
{
    if (!dirOverride.isEmpty())
        return dirOverride + QStringLiteral("/data");
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/fide");
}

void setDirForTesting(const QString &path)
{
    dirOverride = path;
}

QJsonObject config()
{
    return readJson(kConfig).object();
}

void setConfigValue(const QString &key, const QJsonValue &value)
{
    QJsonObject all = config();
    all[key] = value;
    writeJson(kConfig, QJsonDocument(all));
}

QJsonObject pluginState()
{
    return readJson(kPlugins).object();
}

void setPluginState(const QString &key, const QJsonValue &value)
{
    QJsonObject all = pluginState();
    all[key] = value;
    writeJson(kPlugins, QJsonDocument(all));
}

// The size that was asked for. Windows may show a font that only has other sizes.
int pointSize(const QFont &font)
{
    return font.pointSize() > 0 ? font.pointSize() : QFontInfo(font).pointSize();
}

QFont editorFont()
{
    const QJsonObject c = config();
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (const QString family = c[u"fontFamily"].toString(); !family.isEmpty())
        font.setFamilies({family});
    if (const int size = c[u"fontSize"].toInt(); size > 0)
        font.setPointSize(size);
    font.setStyleHint(QFont::Monospace);
    return font;
}

Editor editor()
{
    const QJsonObject c = config();
    Editor e;
    e.font = editorFont();
    if (const int zoomed = pluginState()[u"zoom"].toInt())
        e.font.setPointSize(qBound(6, pointSize(e.font) + zoomed, 48));
    e.lineNumbers = c[u"lineNumbers"].toBool(e.lineNumbers);
    e.highlightLine = c[u"highlightLine"].toBool(e.highlightLine);
    e.autoIndent = c[u"autoIndent"].toBool(e.autoIndent);
    e.insertSpaces = c[u"insertSpaces"].toBool(e.insertSpaces);
    e.tabWidth = qBound(1, c[u"tabWidth"].toInt(e.tabWidth), 16);
    e.autoClose = pluginState()[u"autoClose"].toBool(e.autoClose);
    e.sameNames = pluginState()[u"sameNames"].toBool(e.sameNames);
    e.hints = pluginState()[u"hints"].toBool(e.hints);
    return e;
}

bool autoSave()
{
    return config()[u"autoSave"].toBool();
}

// The former GTK version would drop it from config.json.
bool formatOnSave()
{
    return pluginState()[u"formatOnSave"].toBool();
}

void setFormatOnSave(bool on)
{
    setPluginState(QStringLiteral("formatOnSave"), on);
}

void setAutoClose(bool on)
{
    setPluginState(QStringLiteral("autoClose"), on);
}

void setSameNames(bool on)
{
    setPluginState(QStringLiteral("sameNames"), on);
}

void setHints(bool on)
{
    setPluginState(QStringLiteral("hints"), on);
}

bool panelShown(const QString &panel)
{
    return pluginState()[panel].toBool(true);
}

void setPanelShown(const QString &panel, bool on)
{
    setPluginState(panel, on);
}

void zoom(int steps)
{
    // The size in the preferences stays the normal one.
    const int size = pointSize(editor().font) + steps;
    setPluginState(QStringLiteral("zoom"), steps ? pluginState()[u"zoom"].toInt() + qBound(6, size, 48) - (size - steps) : 0);
}

bool markdownPreview()
{
    return pluginState()[u"markdownPreview"].toBool(true);
}

void setMarkdownPreview(bool on)
{
    setPluginState(QStringLiteral("markdownPreview"), on);
}

QString colorScheme()
{
    return config()[u"colorScheme"].toString(QStringLiteral("system"));
}

bool hasSystemStyle()
{
#ifndef Q_OS_MACOS
    // Fusion is what Qt uses when the desktop has no style for it.
    return systemStyle().compare(u"fusion", Qt::CaseInsensitive) != 0;
#else
    return true;
#endif
}

bool ownStyle()
{
#ifdef Q_OS_MACOS
    return false;
#else
    return pluginState()[u"ownStyle"].toBool(ownStyleByDefault());
#endif
}

void setOwnStyle(bool on)
{
    setPluginState(QStringLiteral("ownStyle"), on);
}

void applyColorScheme()
{
    const QString scheme = colorScheme();
    const bool light = scheme == u"light";
    const bool dark = scheme == u"dark";
    const Qt::ColorScheme wanted = light ? Qt::ColorScheme::Light
        : dark                           ? Qt::ColorScheme::Dark
                                         : Qt::ColorScheme::Unknown;
#ifndef Q_OS_MACOS
    const bool hasSystem = hasSystemStyle();
    static bool flat = false;
    if (flat) {
        QApplication::setPalette(QPalette());
        if (hasSystem) {
            QApplication::setStyle(systemStyle());
            flat = false;
        }
    }
    QGuiApplication::styleHints()->setColorScheme(wanted);
#ifdef Q_OS_WIN
    const bool isDark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    const bool ignored = false;
#else
    // Some desktops, KDE among them, ignore the request, so supply the colors ourselves.
    const bool isDark = QGuiApplication::palette().color(QPalette::Base).lightnessF() < 0.5;
    const bool ignored = (light && isDark) || (dark && !isDark);
#endif
    if (!hasSystem || ownStyle() || ignored) {
        if (!flat)
            QApplication::setStyle(new FlatStyle);
        QApplication::setPalette(FlatStyle::colors(dark || (isDark && !light)));
        flat = true;
    }
    // Our own colors would not follow when the desktop changes between light and dark.
    static const auto follow = QObject::connect(
        QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp,
        [] {
            if (flat && colorScheme() == u"system")
                applyColorScheme();
        },
        Qt::QueuedConnection);
    Q_UNUSED(follow)
#else
    QApplication::setPalette(QPalette()); // to see the one of the system
    QGuiApplication::styleHints()->setColorScheme(wanted);
    const bool isDark = dark || (!light && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    const QColor accent = QGuiApplication::palette().color(QPalette::Accent);
    static bool styled = false;
    if (!std::exchange(styled, true))
        QApplication::setStyle(new MacStyle);
    QApplication::setPalette(MacStyle::colors(isDark, accent));
    // macOS has a smaller one, which does not fit next to the other texts.
    QApplication::setFont(QApplication::font(), "QToolButton");
    static const auto follow = QObject::connect(
        QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp,
        [] {
            if (colorScheme() == u"system")
                applyColorScheme();
        },
        Qt::QueuedConnection);
    Q_UNUSED(follow)
#endif
}

QStringList recentProjects()
{
    QStringList out;
    const QJsonArray paths = readJson(kRecent).array();
    for (const QJsonValue &v : paths)
        if (v.isString())
            out << v.toString();
    return out;
}

void addRecentProject(const QString &path)
{
    QStringList paths = recentProjects();
    paths.removeAll(path);
    paths.prepend(path);
    writeJson(kRecent, QJsonDocument(QJsonArray::fromStringList(paths.mid(0, kMaxRecent))));
}

void removeRecentProject(const QString &path)
{
    QStringList paths = recentProjects();
    paths.removeAll(path);
    writeJson(kRecent, QJsonDocument(QJsonArray::fromStringList(paths)));
}

Workspace workspace(const QString &project)
{
    const QJsonObject o = readJson(kStates).object()[project].toObject();
    Workspace w;
    for (const QJsonValue &v : o[u"openFiles"].toArray())
        w.openFiles << fromUri(v.toString());
    for (const QJsonValue &v : o[u"otherSide"].toArray())
        w.otherSide << fromUri(v.toString());
    w.activeFile = fromUri(o[u"activeUri"].toString());
    w.debug = o[u"debug"].toObject();
    for (const QJsonValue &v : o[u"expandedFolders"].toArray())
        w.expandedFolders << v.toString();
    const QJsonObject cursors = o[u"cursors"].toObject();
    for (auto it = cursors.begin(); it != cursors.end(); ++it) {
        const QJsonObject pos = it.value().toObject();
        w.cursors[fromUri(it.key())] = {pos[u"character"].toInt(), pos[u"line"].toInt()};
    }
    return w;
}

void saveWorkspace(const QString &project, const Workspace &w)
{
    QJsonObject all = readJson(kStates).object();
    QJsonObject o = all[project].toObject(); // keep keys this version does not use
    QJsonArray files;
    for (const QString &path : w.openFiles)
        files << toUri(path);
    QJsonObject cursors;
    for (auto it = w.cursors.begin(); it != w.cursors.end(); ++it)
        cursors[toUri(it.key())] = QJsonObject{{QStringLiteral("line"), it->y()},
                                               {QStringLiteral("character"), it->x()}};
    o[u"openFiles"] = files;
    QJsonArray other;
    for (const QString &path : w.otherSide)
        other << toUri(path);
    o[u"otherSide"] = other;
    o[u"debug"] = w.debug;
    if (w.activeFile.isEmpty())
        o.remove(u"activeUri");
    else
        o[u"activeUri"] = toUri(w.activeFile);
    o[u"expandedFolders"] = QJsonArray::fromStringList(w.expandedFolders);
    o[u"cursors"] = cursors;
    all[project] = o;
    writeJson(kStates, QJsonDocument(all));
}

} // namespace Settings
