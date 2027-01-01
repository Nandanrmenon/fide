#pragma once

#include <QFont>
#include <QHash>
#include <QJsonObject>
#include <QPoint>
#include <QStringList>

// Everything lives as JSON in <config>/fide, using the same files as the former GTK version.
namespace Settings {

struct Editor {
    QFont font;
    bool lineNumbers = true;
    bool highlightLine = true;
    bool autoIndent = true;
    bool insertSpaces = true;
    int tabWidth = 2;
    bool autoClose = true; // brackets and quotes
    bool sameNames = true; // marks where else the name at the cursor is
    bool hints = true; // types and names of parameters between the text, from the language server
};

struct Workspace {
    QStringList openFiles; // absolute paths
    QStringList otherSide; // those of them that are in the second group
    QString activeFile;
    QStringList expandedFolders;    // relative to the project
    QHash<QString, QPoint> cursors; // path -> (character, line)
    QJsonObject debug; // see Debugger::save()
};

QString dir();
// For what Fide downloads.
QString dataDir();
void setDirForTesting(const QString &path);

QJsonObject config();
void setConfigValue(const QString &key, const QJsonValue &value);
// Which plugins are installed and what the user set for them. It has a file of its own
// because the former GTK version drops keys it does not know from config.json.
QJsonObject pluginState();
void setPluginState(const QString &key, const QJsonValue &value);
// As chosen in the preferences, without the zoom.
int pointSize(const QFont &font);
QFont editorFont();
Editor editor();
bool autoSave();
bool formatOnSave();
void setFormatOnSave(bool on);
void setAutoClose(bool on);
void setSameNames(bool on);
void setHints(bool on);
// Whether the user wants "leftPanel" or "rightPanel" in the window.
bool panelShown(const QString &panel);
void setPanelShown(const QString &panel, bool on);
bool markdownPreview();
void setMarkdownPreview(bool on);
// Changes the font size of the editors; 0 goes back to the normal one.
void zoom(int steps);

// "system", "light" or "dark".
QString colorScheme();
// Also applies the style.
void applyColorScheme();
// Whether Qt has a style for the desktop, as for KDE and Windows. Without one Fide always
// uses its own.
bool hasSystemStyle();
// Fide's own style, which is the default on Windows 10.
bool ownStyle();
void setOwnStyle(bool on);

QStringList recentProjects();
void addRecentProject(const QString &path);
void removeRecentProject(const QString &path);

Workspace workspace(const QString &project);
void saveWorkspace(const QString &project, const Workspace &state);

} // namespace Settings
