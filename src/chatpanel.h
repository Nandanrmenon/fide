#pragma once

#include "agents.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QTextBrowser>
#include <QTimer>
#include <QWheelEvent>
#include <QWidget>

#include <functional>
#include <optional>

class AcpClient;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QScrollArea;
class QToolButton;
class QVBoxLayout;
class TerminalView;

// Text of the agent: Markdown, as high as it needs to be.
class ChatText : public QTextBrowser
{
    Q_OBJECT

public:
    explicit ChatText(QWidget *parent = nullptr);
    void add(const QString &text);
    QString text() const { return m_text; }

protected:
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override { event->ignore(); } // the chat scrolls, not this
    QVariant loadResource(int, const QUrl &) override { return {}; }

private:
    void render();
    void fit();

    QString m_text;
    QTimer m_timer;
};

// The conversation with an agent about the project.
class ChatPanel : public QWidget
{
    Q_OBJECT

public:
    // What the user has in front of them.
    struct Context {
        QString path;
        int firstLine = 0; // of the selection, from 0
        int lastLine = 0;
        QString selection;
    };

    explicit ChatPanel(QWidget *parent = nullptr);
    ~ChatPanel() override;

    void setProject(const QString &folder);
    void choose(const QString &agent);
    void newConversation();
    // Claude Code itself, in a terminal in place of the chat.
    void openClaudeCode(const QStringList &arguments = {});
    void setTerminalFont(const QFont &font);
    void send(const QString &text);
    void stop();
    void activate();
    bool isWorking() const { return m_working; }

    std::function<Context()> context;
    // Files as they are in the editors. Writing returns an error message, or an empty string.
    std::function<std::optional<QString>(const QString &path)> readFile;
    std::function<QString(const QString &path, const QString &text)> writeFile;

    // A change as git shows it.
    static QString patch(const QString &name, const QString &before, const QString &now);
    // Whether a file is in the folder, also after following links.
    static bool isInside(const QString &path, const QString &folder);
    // How a file is called in the project, even if the path goes around a link.
    static QString nameIn(const QString &folder, const QString &path);
    // For a shell.
    static QString quoted(const QStringList &command);
    // How Claude Code calls a file, or lines of it, in a text. The lines count from 0; -1 for none.
    static QString mentioned(const QString &path, int firstLine, int lastLine);

    // Shows what the agent would work with.
    void updateContext();

signals:
    void fileRequested(const QString &path, int line);
    void patchRequested(const QString &title, const QString &patch);
    void terminalRequested(const QString &command);
    void message(const QString &text);
    // The agent may be about to read files, or may have changed some.
    void saveRequested();
    void filesChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    class Tool;

    void showWelcome();
    void clearConversation();
    void start();
    void launch(const Agent &agent, const QString &key);
    void end();
    void createSession();
    void findAccount();
    void findCopilotAccount();
    void setAccounts(const QJsonObject &status);
    void setAccount(const QString &text);
    void prompt();
    void finishTurn(const QString &note);
    void fail(const QString &text);
    void notified(const QString &method, const QJsonObject &params);
    void asked(const QJsonValue &id, const QString &method, const QJsonObject &params);
    void updateTool(const QJsonObject &update);
    void askPermission(const QJsonValue &id, const QJsonObject &params);
    void showPlan(const QJsonArray &entries);
    void showSignIn(const QString &why, const QString &reason = {});
    void startClaudeCode(const QStringList &arguments);
    void endClaudeCode();
    void mention();
    void signIn(const QJsonObject &method);
    void askForKey();
    void setOptions(const QJsonValue &result);
    void chooseOption(const QString &id, const QString &value);
    void fillOption(QMenu *menu, const QJsonObject &option);
    void showAgents();
    void showMore();
    void updateState();

    void append(QWidget *widget);
    QLabel *note(const QString &text);
    QWidget *row(const QList<QWidget *> &widgets);

    QString m_project;
    QString m_agentId;
    QPointer<AcpClient> m_client;
    QJsonObject m_abilities;
    QJsonArray m_signIns;
    QString m_session;
    QString m_waitingText; // to be sent once there is a session
    bool m_working = false;
    bool m_usesKey = false; // that Fide keeps
    bool m_stick = true; // scroll along
    QJsonArray m_options;
    QJsonArray m_commands;
    QHash<QString, Tool *> m_tools;
    QList<QPair<QJsonValue, QPointer<QWidget>>> m_questions; // open ones
    QPointer<ChatText> m_answer; // that is being written
    QPointer<QLabel> m_thought;
    QPointer<QLabel> m_plan;
    QPointer<QWidget> m_signInBox;
    QPointer<QLabel> m_status; // what is going on right now

    QToolButton *m_agent;
    QToolButton *m_new;
    QToolButton *m_more;
    QLabel *m_account;
    QPointer<TerminalView> m_terminal;
    QFont m_font;
    QWidget *m_bottom;
    QWidget *m_below; // the terminal
    QToolButton *m_mention;
    QScrollArea *m_scroll;
    QVBoxLayout *m_list;
    QPlainTextEdit *m_input;
    QToolButton *m_attach;
    QToolButton *m_mode;
    QToolButton *m_model;
    QToolButton *m_send;
};
