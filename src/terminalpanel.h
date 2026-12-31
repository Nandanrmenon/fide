#pragma once

#include <QFont>
#include <QTabWidget>

class TerminalView;

// The terminals of a window, each with the user's shell.
class TerminalPanel : public QTabWidget
{
    Q_OBJECT

public:
    explicit TerminalPanel(QWidget *parent = nullptr);
    ~TerminalPanel() override;

    void setFolder(const QString &folder) { m_folder = folder; }
    void setTerminalFont(const QFont &font);
    TerminalView *open();
    TerminalView *current() const;
    // Opens a terminal if there is none, and lets the user type in it.
    void activate();
    void closeAll();

    // The user's shell with its arguments.
    static QStringList shell();

signals:
    void settled();
    void emptied();

private:
    void closeTerminal(QWidget *view);

    QString m_folder;
    QFont m_font;
};
