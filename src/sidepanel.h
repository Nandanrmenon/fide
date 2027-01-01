#pragma once

#include <QHash>
#include <QJsonObject>
#include <QTabWidget>
#include <QUrl>

class ProcessRunner;
class QMenu;

// The right side of the window: the outline, and what plugins add, which are web pages and
// the Android emulator.
class SidePanel : public QTabWidget
{
    Q_OBJECT

public:
    explicit SidePanel(QWidget *parent = nullptr);

    // A tab that is always there.
    void addFixed(QWidget *page, const QIcon &icon, const QString &name);
    // A tab with an icon; the name is in the tool tip.
    static int addIconTab(QTabWidget *tabs, QWidget *page, const QIcon &icon, const QString &name);
    // How wide a side of the window is, 0 if it is hidden or was dragged shut.
    static int widthOf(const QWidget *side);
    // Shows it with at least this width.
    static void reveal(QWidget *side, int width);
    // Takes the room from the editor.
    static void setWidthOf(QWidget *side, int width);

    // Closes the panels that do not belong to the project or its plugins.
    void setProject(const QString &root);
    void fillMenu(QMenu *menu);

    void open(const QString &id);
    // Opens a page in a web panel, or outside Fide if the browser plugin is not installed.
    void openUrl(const QString &id, const QUrl &url);
    // False if there is no emulator panel or it does not know the device.
    bool openEmulator(const QString &device);

    // Looks for addresses in what a running program prints.
    void programStarted(const QJsonObject &command);
    void programOutput(const QString &text);
    void fileSaved();

    static bool hasBrowser();
    static QUrl findUrl(const QString &pattern, const QString &line);

signals:
    // A page became available for the panel.
    void linkFound(const QString &id, const QString &name, const QUrl &url);

private:
    QList<QJsonObject> panels() const;
    QJsonObject panel(const QString &id) const;
    QWidget *page(const QString &id) const;
    bool hasPluginPages() const;
    QWidget *add(const QJsonObject &panel);
    void remove(QWidget *page);
    void startProgram(const QJsonObject &panel, QWidget *page);

    QString m_root;
    int m_narrow = 0; // the width before a plugin needed more
    QJsonObject m_command;
    QString m_line; // the unfinished last line of the output
    QHash<QString, QUrl> m_links; // by panel id
};
