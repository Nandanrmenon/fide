#include "chatpanel.h"

#include "acpclient.h"
#include "forge.h"
#include "icons.h"
#include "linediff.h"
#include "listrows.h"
#include "passwordstore.h"
#include "terminalview.h"
#include "tools.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextBlock>

#include <cmath>

// ---- Text ----

ChatText::ChatText(QWidget *parent) : QTextBrowser(parent)
{
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setOpenLinks(false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);
    // It comes in many small pieces.
    m_timer.setSingleShot(true);
    m_timer.setInterval(60);
    connect(&m_timer, &QTimer::timeout, this, &ChatText::render);
}

void ChatText::add(const QString &text)
{
    m_text += text;
    if (!m_timer.isActive())
        m_timer.start();
}

void ChatText::render()
{
    document()->setMarkdown(m_text, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub | QTextDocument::MarkdownNoHTML));
    // Code gets a background that suits light and dark colors.
    QTextCharFormat code;
    code.setBackground(QColor(128, 128, 128, 40));
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        if (!block.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage) && !block.blockFormat().hasProperty(QTextFormat::BlockCodeFence))
            continue;
        QTextCursor cursor(block);
        QTextBlockFormat format;
        format.setBackground(QColor(128, 128, 128, 40));
        cursor.mergeBlockFormat(format);
    }
    fit();
}

void ChatText::fit()
{
    document()->setTextWidth(viewport()->width());
    setFixedHeight(int(std::ceil(document()->documentLayout()->documentSize().height())) + 2);
}

void ChatText::resizeEvent(QResizeEvent *event)
{
    QTextBrowser::resizeEvent(event);
    if (event->size().width() != event->oldSize().width())
        fit();
}

namespace {

// Not an agent of the protocol, but a program in a terminal.
const QString kClaudeCode = QStringLiteral("claude-code");

QToolButton *flatButton(const QIcon &icon, const QString &toolTip)
{
    auto *button = new QToolButton;
    button->setIcon(icon);
    button->setIconSize({16, 16});
    button->setAutoRaise(true);
    button->setToolTip(toolTip);
    button->setMinimumSize(28, 28);
    return button;
}

// Nothing of an agent is ever read as HTML.
QLabel *plainLabel(const QString &text)
{
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

QString menuText(const QString &text)
{
    return QString(text).replace(u'&', QStringLiteral("&&"));
}

// One line of it that fits into a menu or a row.
QString shortened(const QString &text, qsizetype most = 90)
{
    const QString line = text.simplified();
    return line.size() > most ? line.left(most - 1) + u'…' : line;
}

} // namespace

// ---- What the agent does ----

// A row for one thing, such as reading a file. A click shows the change, the file or the output.
class ChatPanel::Tool : public QWidget
{
public:
    explicit Tool(ChatPanel *panel) : m_panel(panel), m_row(new SideButton(Icons::get(Icons::More), {})), m_output(plainLabel({}))
    {
        m_row->setIconSize({16, 16});
        m_row->setAutoRaise(true);
        m_output->setForegroundRole(QPalette::PlaceholderText);
        m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        m_output->setContentsMargins(28, 0, 4, 4);
        m_output->hide();
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(m_row);
        layout->addWidget(m_output);
        connect(m_row, &QToolButton::clicked, this, [this] { open(); });
    }

    void update(const QJsonObject &update)
    {
        for (const char16_t *key : {u"title", u"kind", u"status", u"rawInput", u"content", u"locations"})
            if (const QJsonValue value = update[QStringView(key)]; !value.isUndefined() && !value.isNull())
                m_state[QStringView(key)] = value;
        const QString status = m_state[u"status"].toString();
        m_row->setIcon(Icons::get(status == u"completed" ? Icons::Check : status == u"failed" ? Icons::Cross : status == u"in_progress" ? Icons::Restart : Icons::More));
        m_row->setText(shortened(m_state[u"title"].toString(), 300));
        m_row->setToolTip(QStringLiteral("<p>%1</p>").arg(m_state[u"title"].toString().left(1000).toHtmlEscaped()));
        if (m_output->isVisible())
            m_output->setText(output());
    }

    bool changesFiles() const
    {
        const QString kind = m_state[u"kind"].toString();
        return kind == u"edit" || kind == u"delete" || kind == u"move" || kind == u"execute" || !changes().isEmpty();
    }

    QString title() const { return m_state[u"title"].toString(); }
    QString commandLine() const
    {
        const QJsonValue command = m_state[u"rawInput"][u"command"];
        return command.isArray() ? command.toVariant().toStringList().join(u' ') : command.toString();
    }

    QString changes() const
    {
        QString out;
        for (const QJsonValue &part : m_state[u"content"].toArray())
            if (part[u"type"].toString() == u"diff")
                out += patch(nameIn(m_panel->m_project, part[u"path"].toString()), part[u"oldText"].toString(), part[u"newText"].toString());
        return out;
    }

    void open()
    {
        if (const QString patch = changes(); !patch.isEmpty())
            emit m_panel->patchRequested(shortened(title(), 30), patch);
        else if (!output().isEmpty()) {
            m_output->setText(output());
            m_output->setVisible(m_output->isHidden());
        } else if (const QJsonValue place = m_state[u"locations"][0]; place.isObject())
            emit m_panel->fileRequested(place[u"path"].toString(), qMax(0, place[u"line"].toInt(1) - 1));
    }

private:
    QString output() const
    {
        QStringList out;
        if (const QString command = commandLine(); !command.isEmpty())
            out << QStringLiteral("$ ") + command;
        for (const QJsonValue &part : m_state[u"content"].toArray())
            if (part[u"type"].toString() == u"content")
                out << part[u"content"][u"text"].toString();
        const QString text = out.join(u'\n').trimmed();
        return text.size() > 6000 ? text.left(6000) + QStringLiteral("\n…") : text;
    }

    ChatPanel *m_panel;
    SideButton *m_row;
    QLabel *m_output;
    QJsonObject m_state;
};

// ---- The panel ----

ChatPanel::ChatPanel(QWidget *parent)
    : QWidget(parent), m_agent(new SideButton(Icons::get(Icons::Chat), {})), m_new(flatButton(Icons::get(Icons::Add), tr("New conversation"))),
      m_more(flatButton(Icons::get(Icons::More), tr("More"))), m_account(plainLabel({})), m_bottom(new QWidget), m_below(new QWidget), m_mention(new QToolButton), m_scroll(new QScrollArea), m_list(nullptr), m_input(new QPlainTextEdit),
      m_attach(new QToolButton), m_mode(new QToolButton), m_model(new QToolButton), m_send(flatButton(Icons::get(Icons::Up), {}))
{
    setObjectName(QStringLiteral("chat"));
    m_agent->setObjectName(QStringLiteral("agent"));
    m_agent->setIconSize({16, 16});
    m_agent->setAutoRaise(true);
    m_agent->setFixedHeight(28);
    m_agent->setToolTip(tr("Choose who answers"));
    auto *top = new QHBoxLayout;
    top->setContentsMargins(6, 6, 6, 4);
    top->setSpacing(2);
    top->addWidget(m_agent, 1);
    top->addWidget(m_new);
    top->addWidget(m_more);

    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(m_scroll->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int most) {
        if (m_stick)
            m_scroll->verticalScrollBar()->setValue(most);
    });
    connect(m_scroll->verticalScrollBar(), &QScrollBar::actionTriggered, this, [this] {
        const QScrollBar *bar = m_scroll->verticalScrollBar();
        m_stick = bar->sliderPosition() >= bar->maximum() - 20;
    });

    m_input->setObjectName(QStringLiteral("prompt"));
    m_input->setTabChangesFocus(true);
    m_input->setFixedHeight(4 * m_input->fontMetrics().lineSpacing() + 12);
    m_input->setToolTip(tr("Enter sends, Shift+Enter starts a new line"));
    m_input->installEventFilter(this);
    m_attach->setObjectName(QStringLiteral("attach"));
    m_attach->setCheckable(true);
    m_attach->setChecked(true);
    for (QToolButton *button : {m_attach, m_mode, m_model}) {
        button->setAutoRaise(true);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    }
    m_attach->setIcon(Icons::get(Icons::Code));
    m_attach->setIconSize({16, 16});
    m_attach->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_send->setObjectName(QStringLiteral("send"));
    auto *below = new QHBoxLayout;
    below->setSpacing(2);
    below->addWidget(m_mode);
    below->addWidget(m_model);
    below->addStretch();
    below->addWidget(m_send);
    auto *bottom = new QVBoxLayout(m_bottom);
    bottom->setContentsMargins(8, 4, 8, 6);
    bottom->setSpacing(4);
    bottom->addWidget(m_attach);
    bottom->addWidget(m_input);
    bottom->addLayout(below);

    m_mention->setObjectName(QStringLiteral("mention"));
    m_mention->setAutoRaise(true);
    m_mention->setIcon(Icons::get(Icons::Add));
    m_mention->setIconSize({16, 16});
    m_mention->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_mention->setFocusPolicy(Qt::NoFocus);
    auto *under = new QHBoxLayout(m_below);
    under->setContentsMargins(8, 4, 8, 6);
    under->addWidget(m_mention);
    under->addStretch();
    m_below->hide();
    connect(m_mention, &QToolButton::clicked, this, &ChatPanel::mention);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_account->setObjectName(QStringLiteral("account"));
    m_account->setForegroundRole(QPalette::PlaceholderText);
    m_account->setContentsMargins(32, 0, 10, 4);
    m_account->hide();
    layout->addLayout(top);
    layout->addWidget(m_account);
    layout->addWidget(m_scroll, 1);
    layout->addWidget(m_bottom);
    layout->addWidget(m_below);

    connect(m_agent, &QToolButton::clicked, this, &ChatPanel::showAgents);
    connect(m_new, &QToolButton::clicked, this, [this] { m_agentId == kClaudeCode ? openClaudeCode() : newConversation(); });
    connect(m_more, &QToolButton::clicked, this, &ChatPanel::showMore);
    connect(m_input, &QPlainTextEdit::textChanged, this, &ChatPanel::updateState);
    connect(m_send, &QToolButton::clicked, this, [this] {
        if (m_working)
            return stop();
        const QString text = m_input->toPlainText().trimmed();
        if (text.isEmpty())
            return;
        m_input->clear();
        send(text);
    });
    const auto optionMenu = [this](QToolButton *button, const QString &category) {
        connect(button, &QToolButton::clicked, this, [this, button, category] {
            for (const QJsonValue &option : std::as_const(m_options))
                if (option[u"category"].toString() == category) {
                    QMenu menu;
                    fillOption(&menu, option.toObject());
                    menu.exec(button->mapToGlobal(QPoint(0, button->height())));
                    return;
                }
        });
    };
    optionMenu(m_mode, QStringLiteral("mode"));
    optionMenu(m_model, QStringLiteral("model"));
    m_agentId = Agents::current();
    clearConversation();
}

ChatPanel::~ChatPanel()
{
    end();
}

bool ChatPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & Qt::ShiftModifier)) {
            if (!m_working)
                m_send->click();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ChatPanel::activate()
{
    updateContext();
    if (m_terminal)
        m_terminal->setFocus();
    else
        m_input->setFocus();
}

void ChatPanel::setProject(const QString &folder)
{
    m_project = folder;
    newConversation();
}

void ChatPanel::append(QWidget *widget)
{
    m_list->insertWidget(m_list->count() - 1, widget); // the last one is the stretch
}

QLabel *ChatPanel::note(const QString &text)
{
    QLabel *label = plainLabel(text);
    label->setForegroundRole(QPalette::PlaceholderText);
    append(label);
    return label;
}

QWidget *ChatPanel::row(const QList<QWidget *> &widgets)
{
    auto *out = new QWidget;
    auto *layout = new QVBoxLayout(out);
    layout->setContentsMargins(0, 2, 0, 6);
    layout->setSpacing(6);
    for (QWidget *widget : widgets)
        layout->addWidget(widget);
    append(out);
    return out;
}

void ChatPanel::clearConversation()
{
    m_tools.clear();
    m_questions.clear();
    m_signInBox.clear();
    m_stick = false; // until something is sent
    auto *content = new QWidget;
    m_list = new QVBoxLayout(content);
    m_list->setContentsMargins(10, 6, 10, 10);
    m_list->setSpacing(6);
    m_list->addStretch(1);
    m_scroll->setWidget(content); // deletes the one before
    content->setAutoFillBackground(false);
    m_scroll->viewport()->setAutoFillBackground(false);
    showWelcome();
    updateState();
}

void ChatPanel::showWelcome()
{
    if (m_agentId == kClaudeCode) {
        note(tr("Claude Code is the program of Anthropic. It works with your Claude subscription, and signs you in with the browser if needed. It reads files as they are saved."));
        auto *button = new QPushButton(tr("Start Claude Code"));
        button->setObjectName(QStringLiteral("startClaudeCode"));
        connect(button, &QPushButton::clicked, this, [this] { openClaudeCode(); }, Qt::QueuedConnection);
        append(button);
        auto *last = new QPushButton(tr("Continue the Last Session"));
        last->setObjectName(QStringLiteral("continueClaudeCode"));
        connect(last, &QPushButton::clicked, this, [this] { openClaudeCode({QStringLiteral("--continue")}); }, Qt::QueuedConnection);
        append(last);
        auto *older = new QPushButton(tr("Choose a Session…"));
        older->setObjectName(QStringLiteral("resumeClaudeCode"));
        connect(older, &QPushButton::clicked, this, [this] { openClaudeCode({QStringLiteral("--resume")}); }, Qt::QueuedConnection);
        append(older);
        return;
    }
    const auto agent = Agents::instance()->find(m_agentId);
    if (agent) {
        note(tr("Ask %1 about this project, or tell it what to change. Its mode, below, says what it may do without asking you. Files with unsaved changes are saved when you send something.").arg(agent->name));
        return;
    }
    note(tr("Choose an agent that helps you to write code. Each one works with your own account or key at its company."));
    const QList<Agent> all = Agents::instance()->all();
    QList<Agent> offered = all.first(Agents::known());
    Agent claudeCode;
    claudeCode.id = kClaudeCode;
    claudeCode.name = tr("Claude Code");
    claudeCode.description = tr("By Anthropic, with a Claude subscription or an API key");
    offered.prepend(claudeCode);
    for (const Agent &one : std::as_const(offered)) {
        auto *button = new SideButton(Icons::get(Icons::Chat), one.name);
        button->setIconSize({16, 16});
        button->setAutoRaise(true);
        button->setToolTip(one.description);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        button->setProperty("agent", one.id);
        connect(button, &QToolButton::clicked, this, [this, id = one.id] { id == kClaudeCode ? openClaudeCode() : choose(id); }, Qt::QueuedConnection); // it deletes the button
        QLabel *about = plainLabel(one.description);
        about->setForegroundRole(QPalette::PlaceholderText);
        about->setContentsMargins(28, 0, 0, 6);
        auto *box = new QWidget;
        auto *layout = new QVBoxLayout(box);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(button);
        layout->addWidget(about);
        append(box);
    }
}

void ChatPanel::choose(const QString &id)
{
    if (!Agents::instance()->find(id))
        return;
    m_agentId = id;
    Agents::setCurrent(id);
    newConversation();
    if (!m_project.isEmpty())
        start();
    m_input->setFocus();
}

void ChatPanel::newConversation()
{
    end();
    clearConversation();
}

void ChatPanel::end()
{
    endClaudeCode();
    if (m_client) {
        m_client->disconnect(this);
        delete m_client;
    }
    m_session.clear();
    m_waitingText.clear();
    m_abilities = {};
    m_signIns = {};
    m_options = {};
    m_commands = {};
    m_working = false;
    setAccount({});
}

void ChatPanel::updateState()
{
    const auto agent = Agents::instance()->find(m_agentId);
    const bool claudeCode = m_agentId == kClaudeCode;
    m_agent->setText(claudeCode ? tr("Claude Code") : agent ? agent->name : tr("Choose an agent"));
    m_scroll->setVisible(!m_terminal);
    m_bottom->setVisible(!claudeCode);
    m_below->setVisible(m_terminal);
    m_input->setPlaceholderText(agent ? tr("Ask %1…").arg(agent->name) : tr("Choose an agent first"));
    m_input->setEnabled(agent && !m_project.isEmpty());
    m_send->setIcon(Icons::get(m_working ? Icons::Stop : Icons::Up));
    m_send->setToolTip(m_working ? tr("Stop") : tr("Send"));
    m_send->setEnabled(m_working || (agent && !m_input->toPlainText().trimmed().isEmpty()));
    m_mode->hide();
    m_model->hide();
    for (const QJsonValue &option : std::as_const(m_options)) {
        const QString category = option[u"category"].toString();
        QToolButton *button = category == u"mode" ? m_mode : category == u"model" ? m_model : nullptr;
        if (!button || option[u"type"].toString() != u"select")
            continue;
        QString shown = option[u"currentValue"].toString();
        for (const QJsonValue &value : option[u"options"].toArray()) {
            if (value[u"value"] == option[u"currentValue"])
                shown = value[u"name"].toString();
            for (const QJsonValue &inner : value[u"options"].toArray())
                if (inner[u"value"] == option[u"currentValue"])
                    shown = inner[u"name"].toString();
        }
        button->setText(menuText(shortened(shown, 18)) + QStringLiteral(" ▾"));
        button->setToolTip(QStringLiteral("<p>%1: %2</p>").arg(option[u"name"].toString().toHtmlEscaped(), shown.toHtmlEscaped()));
        button->show();
    }
}

void ChatPanel::updateContext()
{
    const Context now = context ? context() : Context();
    m_attach->setVisible(!now.path.isEmpty());
    m_mention->setVisible(!now.path.isEmpty());
    const QString name = shortened(QFileInfo(now.path).fileName(), 30);
    const QString text = menuText(now.selection.isEmpty() ? name : QStringLiteral("%1:%2–%3").arg(name).arg(now.firstLine + 1).arg(now.lastLine + 1));
    m_attach->setText(text);
    m_mention->setText(tr("Add %1").arg(text));
    m_mention->setToolTip(now.selection.isEmpty() ? tr("Name the open file in your text") : tr("Name the selected lines in your text"));
    m_attach->setToolTip(now.selection.isEmpty() ? tr("Tell the agent which file is open") : tr("Send the selected lines too"));
}

// ---- Starting ----

void ChatPanel::start()
{
    const auto agent = Agents::instance()->find(m_agentId);
    if (!agent || m_client || m_status || m_project.isEmpty())
        return;
    if (agent->command().isEmpty())
        return fail(tr("%1 needs Node.js, which brings the program npx. Install it from https://nodejs.org and try again.").arg(agent->name));
    if (!agent->isInstalled() && !Agents::isAccepted(agent->id)) {
        if (QMessageBox::question(this, tr("Download %1").arg(agent->name),
                                  tr("Fide starts %1 with npx, which downloads the package %2 and keeps it. It can be a few hundred megabytes.\n\n"
                                     "An agent sends parts of your project to its company, and can read and change files and run commands as you. Use it with projects you trust.")
                                      .arg(agent->name, agent->package),
                                  QMessageBox::Yes | QMessageBox::Cancel)
            != QMessageBox::Yes)
            return fail(tr("%1 was not downloaded.").arg(agent->name));
        Agents::accept(agent->id);
    }
    if (agent->keyVariable.isEmpty() || !Agents::hasKey(agent->id))
        return launch(*agent, {});
    m_status = note(tr("Waiting for the password store…"));
    PasswordStore::read(Agents::keyName(agent->id), [self = QPointer(this), agent = *agent](const QString &key) {
        if (!self || self->m_client || self->m_agentId != agent.id)
            return;
        delete self->m_status;
        self->launch(agent, key);
    });
}

void ChatPanel::launch(const Agent &agent, const QString &key)
{
    QHash<QString, QString> variables = agent.variables;
    if (!key.isEmpty())
        variables[agent.keyVariable] = key;
    m_usesKey = !key.isEmpty();
    m_client = new AcpClient(this);
    AcpClient *client = m_client;
    connect(client, &AcpClient::notified, this, &ChatPanel::notified);
    connect(client, &AcpClient::asked, this, &ChatPanel::asked);
    connect(client, &AcpClient::ended, this, [this, client](const QString &reason) {
        const QString log = client->log();
        client->deleteLater();
        m_client.clear();
        m_session.clear();
        m_waitingText.clear();
        m_options = {};
        m_commands = {};
        setAccount({});
        fail(log.isEmpty() ? reason : reason + QStringLiteral("\n\n") + log.right(1500));
    });
    m_status = note(tr("Starting %1… The first time takes longer, as it is downloaded.").arg(agent.name));
    client->start(agent.command(), variables, m_project);
    const QJsonObject abilities = {
        {QStringLiteral("fs"), QJsonObject{{QStringLiteral("readTextFile"), true}, {QStringLiteral("writeTextFile"), true}}},
#ifndef Q_OS_WIN // the shell there would read the arguments in its own way
        {QStringLiteral("auth"), QJsonObject{{QStringLiteral("terminal"), true}}},
        {QStringLiteral("_meta"), QJsonObject{{QStringLiteral("terminal-auth"), true}}},
#endif
    };
    client->request(QStringLiteral("initialize"),
                    {{QStringLiteral("protocolVersion"), 1}, {QStringLiteral("clientCapabilities"), abilities},
                     {QStringLiteral("clientInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("fide")}, {QStringLiteral("title"), QStringLiteral("Fide")},
                                                                {QStringLiteral("version"), QApplication::applicationVersion()}}}},
                    [this, agent, key](const QJsonValue &result, const AcpClient::Error *error) {
                        if (error)
                            return fail(error->message);
                        m_abilities = result[u"agentCapabilities"].toObject();
                        m_signIns = result[u"authMethods"].toArray();
                        if (key.isEmpty() || agent.keyMethod.isEmpty())
                            return createSession();
                        m_client->request(QStringLiteral("authenticate"), {{QStringLiteral("methodId"), agent.keyMethod}}, [this](const QJsonValue &, const AcpClient::Error *error) {
                            if (error)
                                return showSignIn(error->message, error->reason);
                            createSession();
                        });
                    });
}

void ChatPanel::createSession()
{
    m_client->request(QStringLiteral("session/new"), {{QStringLiteral("cwd"), m_project}, {QStringLiteral("mcpServers"), QJsonArray()}},
                      [this](const QJsonValue &result, const AcpClient::Error *error) {
                          if (error && error->code == AcpClient::AuthRequired)
                              return showSignIn(error->message, error->reason);
                          if (error)
                              return fail(error->message);
                          delete m_status;
                          delete m_signInBox;
                          m_session = result[u"sessionId"].toString();
                          setOptions(result);
                          findAccount();
                          if (!m_waitingText.isEmpty())
                              prompt();
                      });
}

// ---- Whose account it is ----

void ChatPanel::setAccount(const QString &text)
{
    m_account->setText(text);
    m_account->setVisible(!text.isEmpty());
}

void ChatPanel::setAccounts(const QJsonObject &status)
{
    QStringList shown;
    const QJsonArray accounts = status[u"accounts"].toArray();
    for (const QJsonValue &account : accounts) {
        if (!account[u"active"].toBool() && accounts.size() > 1)
            continue;
        QString who = account[u"email"].toString();
        if (who.isEmpty())
            who = account[u"name"].toString();
        const QString label = account[u"label"].toString();
        shown << (who.isEmpty() ? label : QStringLiteral("%1 (%2)").arg(who, label));
    }
    setAccount(shown.isEmpty() ? QString() : tr("Account: %1").arg(shown.join(QStringLiteral(", "))));
}

void ChatPanel::findAccount()
{
    if (m_abilities[u"auth"][u"status"].isObject()) {
        m_client->request(QStringLiteral("auth/status"), {}, [this](const QJsonValue &result, const AcpClient::Error *error) {
            if (!error)
                setAccounts(result.toObject());
        });
    } else if (m_usesKey) {
        setAccount(tr("Account: your API key"));
    } else if (m_agentId == u"github-copilot-cli") {
        findCopilotAccount();
    }
}

// Copilot does not tell, so this looks where it does, in the same order:
// https://docs.github.com/copilot/how-tos/copilot-cli/set-up-copilot-cli/authenticate-copilot-cli
void ChatPanel::findCopilotAccount()
{
    const QProcessEnvironment environment = Tools::environment();
    for (const char *name : {"COPILOT_GITHUB_TOKEN", "GH_TOKEN", "GITHUB_TOKEN"})
        if (!environment.value(QString::fromLatin1(name)).isEmpty())
            return setAccount(tr("Account: of the token in %1").arg(QString::fromLatin1(name)));

    QFile file(environment.value(QStringLiteral("COPILOT_HOME"), QDir::homePath() + QStringLiteral("/.copilot")) + QStringLiteral("/config.json"));
    if (file.open(QIODevice::ReadOnly)) {
        QByteArray text;
        for (const QByteArray &line : file.readAll().split('\n'))
            if (!line.trimmed().startsWith("//"))
                text += line + '\n';
        const QJsonObject config = QJsonDocument::fromJson(text).object();
        const QJsonArray users = config[u"loggedInUsers"].toArray();
        QString login = config[u"lastLoggedInUser"][u"login"].toString();
        if (login.isEmpty())
            login = users[0][u"login"].toString();
        if (!users.isEmpty() && !login.isEmpty())
            return setAccount(tr("Account: %1").arg(login));
    }

    const QString gh = Tools::find(QStringLiteral("gh"));
    if (gh.isEmpty())
        return;
    auto *process = new QProcess(m_client); // not needed any longer than it
    process->setProcessEnvironment(environment);
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::finished, this, [this, process] {
        static const QRegularExpression account(QStringLiteral("Logged in to github\\.com (?:account|as) ([\\w-]+)"));
        const QString login = account.match(QString::fromUtf8(process->readAll())).captured(1);
        if (!login.isEmpty())
            setAccount(tr("Account: %1, signed in with the program gh").arg(login));
        process->deleteLater();
    });
    process->start(gh, {QStringLiteral("auth"), QStringLiteral("status"), QStringLiteral("--active"), QStringLiteral("--hostname"), QStringLiteral("github.com")});
}

void ChatPanel::fail(const QString &text)
{
    delete m_status;
    finishTurn(text);
}

// ---- Signing in ----

void ChatPanel::showSignIn(const QString &why, const QString &reason)
{
    delete m_status;
    delete m_signInBox;
    const auto agent = Agents::instance()->find(m_agentId);
    if (!agent)
        return;
    const bool subscription = reason == u"claude_subscription_not_supported";
    QList<QWidget *> widgets;
    if (subscription)
        widgets << plainLabel(tr("You are signed in with a Claude subscription. Anthropic allows those only in its own programs, so this chat cannot use it.\n\n"
                                 "Claude Code works with your subscription, and opens here too. To use this chat, sign in to the Anthropic Console or enter an API key, which are billed separately."));
    else
        widgets << plainLabel(tr("%1 needs you to sign in.").arg(agent->name) + (why.isEmpty() ? QString() : u'\n' + why));
    for (const QJsonValue &method : std::as_const(m_signIns)) {
        // The one that reads the key has a button of its own, and a gateway needs more than a button.
        if (method[u"id"].toString() == agent->keyMethod || method[u"_meta"][u"gateway"].isObject())
            continue;
        auto *button = new QPushButton(menuText(method[u"name"].toString()));
        button->setToolTip(QStringLiteral("<p>%1</p>").arg(method[u"description"].toString().toHtmlEscaped()));
        connect(button, &QPushButton::clicked, this, [this, method] { signIn(method.toObject()); });
        widgets << button;
    }
    if (!agent->keyVariable.isEmpty()) {
        auto *button = new QPushButton(tr("Enter an API Key…"));
        button->setObjectName(QStringLiteral("enterKey"));
        connect(button, &QPushButton::clicked, this, &ChatPanel::askForKey);
        widgets << button;
    }
    auto *again = new QPushButton(tr("Try Again"));
    connect(again, &QPushButton::clicked, this, [this] {
        const QString text = m_waitingText;
        end();
        delete m_signInBox;
        m_waitingText = text;
        m_working = !text.isEmpty();
        start();
        updateState();
    }, Qt::QueuedConnection); // it deletes the button
    widgets << again;
    if (agent->id == u"claude-acp") {
        auto *terminal = new QPushButton(tr("Use Claude Code Here"));
        terminal->setToolTip(tr("With a Claude subscription, use Claude Code itself: it has a sign-in of its own."));
        connect(terminal, &QPushButton::clicked, this, [this] { openClaudeCode(); }, Qt::QueuedConnection); // it deletes the button
        widgets.insert(subscription ? 1 : widgets.size(), terminal);
    }
    m_signInBox = row(widgets);
}

void ChatPanel::openClaudeCode(const QStringList &arguments)
{
    if (!Tools::find(QStringLiteral("claude")).isEmpty())
        return startClaudeCode(arguments);
    const QString package = QStringLiteral("@anthropic-ai/claude-code");
    if (Tools::find(QStringLiteral("npx")).isEmpty()) {
        QMessageBox::information(this, tr("Claude Code"), tr("Claude Code is not installed. Install it as https://code.claude.com/docs says, or install Node.js from https://nodejs.org, and try again."));
        return;
    }
    if (!Agents::isAccepted(package)) {
        if (QMessageBox::question(this, tr("Download Claude Code"),
                                  tr("Claude Code is not installed. Fide can start it with npx, which downloads the package %1 of Anthropic and keeps it. It can be a few hundred megabytes.").arg(package),
                                  QMessageBox::Yes | QMessageBox::Cancel)
            != QMessageBox::Yes)
            return;
        Agents::accept(package);
    }
    startClaudeCode(arguments);
}

void ChatPanel::startClaudeCode(const QStringList &arguments)
{
    if (m_project.isEmpty())
        return;
    m_agentId = kClaudeCode;
    Agents::setCurrent(kClaudeCode);
    newConversation();
    m_terminal = new TerminalView;
    m_terminal->setTerminalFont(m_font);
    static_cast<QVBoxLayout *>(layout())->insertWidget(layout()->indexOf(m_scroll), m_terminal, 1);
    connect(m_terminal, &TerminalView::settled, this, &ChatPanel::filesChanged);
    connect(m_terminal, &TerminalView::finished, this, [this](bool failed) {
        emit filesChanged();
        if (!failed) // or there is something to read
            newConversation();
    }, Qt::QueuedConnection); // it deletes the terminal
    updateState();
    updateContext();
    layout()->activate(); // so that it starts with the right size

    QProcessEnvironment environment = Tools::environment();
    environment.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
    environment.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
    environment.remove(QStringLiteral("COLUMNS"));
    environment.remove(QStringLiteral("LINES"));
    const QString claude = Tools::find(QStringLiteral("claude"));
    if (claude.isEmpty())
        m_terminal->start(Tools::find(QStringLiteral("npx")), QStringList{QStringLiteral("--yes"), QStringLiteral("@anthropic-ai/claude-code")} + arguments, m_project, environment);
    else
        m_terminal->start(claude, arguments, m_project, environment);
    m_terminal->setFocus();
}

void ChatPanel::endClaudeCode()
{
    if (!m_terminal)
        return;
    m_terminal->disconnect(this);
    delete m_terminal;
}

void ChatPanel::setTerminalFont(const QFont &font)
{
    m_font = font;
    if (m_terminal)
        m_terminal->setTerminalFont(font);
}

QString ChatPanel::mentioned(const QString &path, int firstLine, int lastLine)
{
    QString out = path;
    if (firstLine >= 0)
        out += QStringLiteral("#L%1-%2").arg(firstLine + 1).arg(lastLine + 1);
    return path.contains(u' ') ? QStringLiteral("@\"") + out + u'"' : u'@' + out;
}

void ChatPanel::mention()
{
    const Context now = context ? context() : Context();
    if (!m_terminal || now.path.isEmpty())
        return;
    const bool lines = !now.selection.isEmpty();
    emit saveRequested(); // it reads the file itself
    if (!m_terminal)
        return;
    m_terminal->paste(mentioned(QDir(m_project).relativeFilePath(now.path), lines ? now.firstLine : -1, lines ? now.lastLine : -1) + u' ');
    m_terminal->setFocus();
}

QString ChatPanel::quoted(const QStringList &command)
{
    static const QRegularExpression simple(QStringLiteral("^[\\w@%+=:,./-]+$"));
    QStringList out;
    for (const QString &word : command)
        out << (simple.match(word).hasMatch() ? word : u'\'' + QString(word).replace(u'\'', QStringLiteral("'\\''")) + u'\'');
    return out.join(u' ');
}

void ChatPanel::signIn(const QJsonObject &method)
{
    const auto agent = Agents::instance()->find(m_agentId);
    if (!agent || !m_client)
        return;
    const auto words = [](const QJsonValue &list) {
        QStringList out;
        for (const QJsonValue &word : list.toArray())
            out << word.toString();
        return out;
    };
    const QJsonValue older = method[u"_meta"][u"terminal-auth"]; // as before the protocol had it
    const bool inTerminal = method[u"type"].toString() == u"terminal";
    if (inTerminal || older.isObject()) {
        QStringList command;
        if (inTerminal) {
            command = agent->command() + words(method[u"args"]);
            const QJsonObject variables = method[u"env"].toObject();
            // Others could change which program is started.
            static const QRegularExpression harmless(QStringLiteral("^(?!PATH$|LD_|DYLD_|NODE_|BASH_ENV$|ENV$|PYTHON|HTTPS?_PROXY$|SSL_)[A-Z][A-Z0-9_]*$"));
            QStringList set;
            for (auto it = variables.begin(); it != variables.end(); ++it)
                if (harmless.match(it.key()).hasMatch())
                    set << it.key() + u'=' + it.value().toString();
            if (!set.isEmpty())
                command = QStringList{QStringLiteral("env")} + set + command;
        } else {
            command = QStringList{older[u"command"].toString()} + words(older[u"args"]);
        }
        emit terminalRequested(quoted(command));
        emit message(tr("Sign in there, and then click Try Again in the chat."));
        return;
    }
    emit message(tr("Go on in your browser…"));
    m_client->request(QStringLiteral("authenticate"), {{QStringLiteral("methodId"), method[u"id"]}}, [this](const QJsonValue &, const AcpClient::Error *error) {
        if (error)
            return showSignIn(error->message, error->reason);
        delete m_signInBox;
        createSession();
    });
}

void ChatPanel::askForKey()
{
    const auto agent = Agents::instance()->find(m_agentId);
    if (!agent || agent->keyVariable.isEmpty())
        return;
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(tr("API Key for %1").arg(agent->name));
    dialog->setLabelText(tr("You get one at %1. What the agent does is billed to it.\nFide keeps it in the password store of your system. Leave it empty to delete it.").arg(agent->keyPage.toString()));
    dialog->setTextEchoMode(QLineEdit::Password);
    connect(dialog, &QInputDialog::textValueSelected, this, [this, id = agent->id](const QString &text) {
        const QString key = text.trimmed(), waiting = m_waitingText;
        const auto again = [this, waiting] {
            end();
            delete m_signInBox;
            m_waitingText = waiting;
            m_working = !waiting.isEmpty();
            start();
            updateState();
        };
        if (key.isEmpty()) {
            PasswordStore::remove(Agents::keyName(id));
            Agents::setHasKey(id, false);
            return again();
        }
        PasswordStore::write(Agents::keyName(id), key, [self = QPointer(this), id, again](bool ok) {
            if (!self)
                return;
            if (!ok)
                return self->fail(tr("The key could not be kept, as the system has no open password store."));
            Agents::setHasKey(id, true);
            again();
        });
    });
    dialog->open();
}

// ---- The conversation ----

void ChatPanel::send(const QString &text)
{
    if (m_working || text.isEmpty() || m_project.isEmpty())
        return;
    m_stick = true;
    auto *said = plainLabel(text);
    said->setMargin(8);
    said->setAutoFillBackground(true);
    said->setBackgroundRole(QPalette::Base);
    append(said);
    m_waitingText = text;
    m_working = true;
    updateState();
    if (!m_session.isEmpty())
        prompt();
    else if (!m_client)
        start();
    else if (m_signInBox)
        showSignIn({}); // at the end, where the user is looking
}

void ChatPanel::prompt()
{
    emit saveRequested(); // the agent reads many files itself
    if (!m_client || m_session.isEmpty() || m_waitingText.isEmpty())
        return; // stopped while there was a question about a file
    const QString text = m_waitingText;
    QJsonArray parts = {QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), std::exchange(m_waitingText, {})}}};
    const Context now = context && m_attach->isChecked() ? context() : Context();
    if (!now.path.isEmpty()) {
        const QString uri = QUrl::fromLocalFile(now.path).toString(QUrl::FullyEncoded), name = QFileInfo(now.path).fileName();
        if (now.selection.isEmpty())
            parts << QJsonObject{{QStringLiteral("type"), QStringLiteral("resource_link")}, {QStringLiteral("uri"), uri}, {QStringLiteral("name"), name}};
        else if (m_abilities[u"promptCapabilities"][u"embeddedContext"].toBool())
            parts << QJsonObject{{QStringLiteral("type"), QStringLiteral("resource")},
                                 {QStringLiteral("resource"), QJsonObject{{QStringLiteral("uri"), uri + QStringLiteral("#L%1-L%2").arg(now.firstLine + 1).arg(now.lastLine + 1)},
                                                                          {QStringLiteral("text"), now.selection}}}};
        else
            parts << QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                 {QStringLiteral("text"), QStringLiteral("%1, lines %2-%3:\n%4").arg(now.path).arg(now.firstLine + 1).arg(now.lastLine + 1).arg(now.selection)}};
    }
    m_answer.clear();
    m_thought.clear();
    m_plan.clear();
    m_status = note(tr("Working…"));
    m_client->request(QStringLiteral("session/prompt"), {{QStringLiteral("sessionId"), m_session}, {QStringLiteral("prompt"), parts}},
                      [this, text](const QJsonValue &result, const AcpClient::Error *error) {
                          delete m_status;
                          const auto keepText = [&] { // to send it again after the sign-in
                              if (m_input->toPlainText().isEmpty())
                                  m_input->setPlainText(text);
                          };
                          if (error && error->code == AcpClient::AuthRequired) {
                              finishTurn({});
                              keepText();
                              return showSignIn(error->message, error->reason);
                          }
                          if (error) {
                              finishTurn(error->message);
                              // Some say only here that nobody is signed in.
                              static const QRegularExpression account(QStringLiteral("auth|log ?in|sign ?in|credential|api key"), QRegularExpression::CaseInsensitiveOption);
                              if (account.match(error->message).hasMatch()) {
                                  keepText();
                                  showSignIn({});
                              }
                              return;
                          }
                          const QString reason = result[u"stopReason"].toString();
                          finishTurn(reason == u"cancelled"           ? tr("Stopped.")
                                         : reason == u"refusal"           ? tr("The agent does not want to go on with this.")
                                         : reason == u"max_tokens"        ? tr("The answer became too long.")
                                         : reason == u"max_turn_requests" ? tr("The agent took the most steps it may. Tell it to go on if you like.")
                                                                          : QString());
                      });
}

void ChatPanel::stop()
{
    // Questions that are open are answered with it.
    for (const auto &[id, box] : std::exchange(m_questions, {})) {
        if (m_client)
            m_client->answer(id, {{QStringLiteral("outcome"), QJsonObject{{QStringLiteral("outcome"), QStringLiteral("cancelled")}}}});
        delete box;
    }
    if (!m_session.isEmpty() && m_waitingText.isEmpty()) {
        m_client->notify(QStringLiteral("session/cancel"), {{QStringLiteral("sessionId"), m_session}});
        return; // it answers the prompt then
    }
    end();
    fail(tr("Stopped."));
}

void ChatPanel::finishTurn(const QString &text)
{
    for (const auto &[id, box] : std::exchange(m_questions, {}))
        delete box;
    m_answer.clear();
    m_working = false;
    if (!text.isEmpty())
        note(text);
    updateState();
    emit filesChanged();
}

void ChatPanel::notified(const QString &method, const QJsonObject &params)
{
    if (method == u"auth/status_update")
        return setAccounts(params);
    if (method != u"session/update" || (!m_session.isEmpty() && params[u"sessionId"].toString() != m_session))
        return;
    const QJsonObject update = params[u"update"].toObject();
    const QString kind = update[u"sessionUpdate"].toString();
    const auto statusLast = [this] { // below all that is new
        if (m_status) {
            m_list->removeWidget(m_status);
            append(m_status);
        }
    };
    if (kind == u"agent_message_chunk") {
        m_thought.clear();
        if (!m_answer) {
            m_answer = new ChatText;
            connect(m_answer, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
                const QString path = url.isLocalFile() ? url.toLocalFile() : url.isRelative() ? QDir(m_project).absoluteFilePath(url.path()) : QString();
                if (path.isEmpty())
                    return ForgePage::openUrl(url);
                static const QRegularExpression line(QStringLiteral("^L?(\\d+)"));
                emit fileRequested(path, qMax(0, line.match(url.fragment()).captured(1).toInt() - 1));
            });
            append(m_answer);
            statusLast();
        }
        m_answer->add(update[u"content"][u"text"].toString());
    } else if (kind == u"agent_thought_chunk") {
        m_answer.clear();
        if (!m_thought) {
            m_thought = note({});
            QFont font = m_thought->font();
            font.setItalic(true);
            m_thought->setFont(font);
            statusLast();
        }
        m_thought->setText(m_thought->text() + update[u"content"][u"text"].toString());
    } else if (kind == u"tool_call" || kind == u"tool_call_update") {
        updateTool(update);
        statusLast();
    } else if (kind == u"plan") {
        showPlan(update[u"entries"].toArray());
        statusLast();
    } else if (kind == u"available_commands_update") {
        m_commands = update[u"availableCommands"].toArray();
    } else if (kind == u"config_option_update") {
        setOptions(update);
    } else if (kind == u"current_mode_update") {
        for (qsizetype i = 0; i < m_options.size(); ++i)
            if (m_options[i][u"category"].toString() == u"mode") {
                QJsonObject mode = m_options[i].toObject();
                mode[u"currentValue"] = update[u"currentModeId"];
                m_options[i] = mode;
            }
        updateState();
    } else if (kind == u"notice") {
        m_answer.clear();
        note(update[u"title"].toString() + u'\n' + update[u"description"].toString());
        statusLast();
    }
}

void ChatPanel::updateTool(const QJsonObject &update)
{
    const QString id = update[u"toolCallId"].toString();
    Tool *&tool = m_tools[id];
    if (!tool) {
        m_answer.clear(); // what comes after it is a new paragraph
        m_thought.clear();
        tool = new Tool(this);
        append(tool);
    }
    tool->update(update);
    const QString status = update[u"status"].toString();
    if ((status == u"completed" || status == u"failed") && tool->changesFiles())
        emit filesChanged();
}

void ChatPanel::showPlan(const QJsonArray &entries)
{
    QStringList lines;
    for (const QJsonValue &entry : entries) {
        const QString status = entry[u"status"].toString();
        lines << (status == u"completed" ? QStringLiteral("✓ ") : status == u"in_progress" ? QStringLiteral("▸ ") : QStringLiteral("○ ")) + entry[u"content"].toString();
    }
    if (!m_plan) {
        m_answer.clear();
        m_plan = plainLabel({});
        append(m_plan);
    }
    m_plan->setText(lines.join(u'\n'));
}

// ---- What the agent wants from Fide ----

// Without links. The file may not be there yet, nor its folders. Empty if that is not known.
static QString realPath(const QString &path)
{
    if (!QDir::isAbsolutePath(path))
        return {};
    QString existing = QDir::cleanPath(path), rest;
    while (!QFileInfo::exists(existing)) {
        if (QFileInfo(existing).isSymLink()) // to something that is not there
            return {};
        const QString parent = QFileInfo(existing).path();
        if (parent == existing)
            return {};
        rest = u'/' + QFileInfo(existing).fileName() + rest;
        existing = parent;
    }
    return QFileInfo(existing).canonicalFilePath() + rest;
}

bool ChatPanel::isInside(const QString &path, const QString &folder)
{
    const QString real = realPath(path), root = QFileInfo(folder).canonicalFilePath();
    return !root.isEmpty() && real.startsWith(root.endsWith(u'/') ? root : root + u'/');
}

QString ChatPanel::nameIn(const QString &folder, const QString &path)
{
    // Agents may resolve the links in the path of the project.
    if (isInside(path, folder))
        return QDir(QFileInfo(folder).canonicalFilePath()).relativeFilePath(realPath(path));
    return QDir(folder).relativeFilePath(path);
}

void ChatPanel::asked(const QJsonValue &id, const QString &method, const QJsonObject &params)
{
    if (method == u"session/request_permission")
        return askPermission(id, params);
    const QString path = params[u"path"].toString();
    const bool reads = method == u"fs/read_text_file", writes = method == u"fs/write_text_file";
    if (!reads && !writes)
        return m_client->refuse(id, -32601, QStringLiteral("Method not found"));
    if (!isInside(path, m_project))
        return m_client->refuse(id, -32602, QStringLiteral("The file is not in the project"));
    if (writes) {
        const QString error = writeFile ? writeFile(path, params[u"content"].toString()) : QStringLiteral("Not possible");
        if (!error.isEmpty())
            return m_client->refuse(id, -32603, error);
        m_client->answer(id, {});
        emit filesChanged();
        return;
    }
    const std::optional<QString> text = readFile ? readFile(path) : std::nullopt;
    if (!text)
        return m_client->refuse(id, -32002, QStringLiteral("The file could not be read"));
    QString part = *text;
    if (params.contains(u"line") || params.contains(u"limit"))
        part = part.split(u'\n').mid(qMax(0, params[u"line"].toInt(1) - 1), params[u"limit"].toInt(-1)).join(u'\n');
    m_client->answer(id, {{QStringLiteral("content"), part}});
}

void ChatPanel::askPermission(const QJsonValue &id, const QJsonObject &params)
{
    const QJsonObject call = params[u"toolCall"].toObject();
    updateTool(call);
    Tool *tool = m_tools[call[u"toolCallId"].toString()];
    QString question = tr("May the agent do this?") + u'\n' + tool->title();
    if (const QString command = tool->commandLine(); !command.isEmpty() && !tool->title().contains(command))
        question += QStringLiteral("\n$ ") + command;
    QList<QWidget *> widgets = {plainLabel(question)};
    if (!tool->changes().isEmpty()) {
        auto *show = new QPushButton(tr("Show Changes"));
        connect(show, &QPushButton::clicked, tool, [tool] { tool->open(); });
        widgets << show;
    }
    auto *box = new QFrame;
    box->setObjectName(QStringLiteral("permission"));
    box->setFrameShape(QFrame::StyledPanel);
    auto *layout = new QVBoxLayout(box);
    for (const QJsonValue &option : params[u"options"].toArray()) {
        auto *button = new QPushButton(menuText(shortened(option[u"name"].toString(), 60)));
        button->setProperty("kind", option[u"kind"].toString());
        connect(button, &QPushButton::clicked, this, [this, id, box, chosen = option[u"optionId"]] {
            m_questions.removeIf([&](const auto &one) { return one.second == box; });
            if (m_client)
                m_client->answer(id, {{QStringLiteral("outcome"), QJsonObject{{QStringLiteral("outcome"), QStringLiteral("selected")}, {QStringLiteral("optionId"), chosen}}}});
            box->hide();
            box->deleteLater();
            m_input->setFocus();
        });
        widgets << button;
    }
    for (QWidget *widget : std::as_const(widgets))
        layout->addWidget(widget);
    append(box);
    m_questions << qMakePair(id, QPointer<QWidget>(box));
    m_stick = true;
    emit message(tr("The agent has a question in the chat."));
}

// ---- Options ----

void ChatPanel::setOptions(const QJsonValue &result)
{
    if (result[u"configOptions"].isArray())
        m_options = result[u"configOptions"].toArray();
    // Older agents only have modes.
    const bool hasMode = std::any_of(m_options.begin(), m_options.end(), [](const QJsonValue &one) { return one[u"category"].toString() == u"mode"; });
    if (const QJsonValue modes = result[u"modes"]; modes.isObject() && !hasMode) {
        QJsonArray values;
        for (const QJsonValue &mode : modes[u"availableModes"].toArray())
            values << QJsonObject{{QStringLiteral("value"), mode[u"id"]}, {QStringLiteral("name"), mode[u"name"]}, {QStringLiteral("description"), mode[u"description"]}};
        m_options << QJsonObject{{QStringLiteral("id"), QString()}, {QStringLiteral("name"), tr("Mode")}, {QStringLiteral("category"), QStringLiteral("mode")},
                                 {QStringLiteral("type"), QStringLiteral("select")}, {QStringLiteral("currentValue"), modes[u"currentModeId"]}, {QStringLiteral("options"), values}};
    }
    updateState();
}

void ChatPanel::fillOption(QMenu *menu, const QJsonObject &option)
{
    const QString id = option[u"id"].toString();
    menu->setToolTipsVisible(true);
    const auto add = [&](const QJsonValue &value) {
        QAction *action = menu->addAction(menuText(value[u"name"].toString()), this, [this, id, chosen = value[u"value"].toString()] { chooseOption(id, chosen); });
        action->setToolTip(QStringLiteral("<p>%1</p>").arg(value[u"description"].toString().toHtmlEscaped()));
        action->setCheckable(true);
        action->setChecked(value[u"value"] == option[u"currentValue"]);
    };
    for (const QJsonValue &value : option[u"options"].toArray()) {
        if (!value[u"options"].isArray()) {
            add(value);
            continue;
        }
        menu->addSection(menuText(value[u"name"].toString()));
        for (const QJsonValue &inner : value[u"options"].toArray())
            add(inner);
    }
}

void ChatPanel::chooseOption(const QString &id, const QString &value)
{
    if (!m_client || m_session.isEmpty())
        return;
    const auto done = [this, id, value](const QJsonValue &result, const AcpClient::Error *error) {
        if (error) {
            note(error->message);
            return;
        }
        for (qsizetype i = 0; i < m_options.size(); ++i)
            if (m_options[i][u"id"].toString() == id) {
                QJsonObject option = m_options[i].toObject();
                option[u"currentValue"] = value;
                m_options[i] = option;
            }
        setOptions(result);
    };
    if (id.isEmpty())
        m_client->request(QStringLiteral("session/set_mode"), {{QStringLiteral("sessionId"), m_session}, {QStringLiteral("modeId"), value}}, done);
    else
        m_client->request(QStringLiteral("session/set_config_option"),
                          {{QStringLiteral("sessionId"), m_session}, {QStringLiteral("configId"), id}, {QStringLiteral("value"), value}}, done);
}

void ChatPanel::showAgents()
{
    Agents *agents = Agents::instance();
    agents->update();
    QMenu menu;
    menu.setToolTipsVisible(true);
    QMenu *others = nullptr;
    const QList<Agent> all = agents->all();
    for (qsizetype i = 0; i < all.size(); ++i) {
        if (i == Agents::known())
            others = menu.addMenu(tr("Others"));
        QAction *action = (others ? others : &menu)->addAction(menuText(all[i].name), this, [this, id = all[i].id] { choose(id); });
        action->setToolTip(QStringLiteral("<p>%1</p>").arg(all[i].description.toHtmlEscaped()));
        action->setCheckable(true);
        action->setChecked(all[i].id == m_agentId);
    }
    if (others)
        others->setToolTipsVisible(true);
    menu.addSeparator();
    menu.addAction(tr("Claude Code"), this, [this] { openClaudeCode(); })
        ->setToolTip(tr("The program of Anthropic. It also works with a Claude subscription."));
    menu.exec(m_agent->mapToGlobal(QPoint(0, m_agent->height())));
}

void ChatPanel::showMore()
{
    const auto agent = Agents::instance()->find(m_agentId);
    QMenu menu;
    if (m_agentId == kClaudeCode) {
        menu.addAction(tr("New Session"), this, [this] { openClaudeCode(); });
        menu.addAction(tr("Continue the Last Session"), this, [this] { openClaudeCode({QStringLiteral("--continue")}); });
        menu.addAction(tr("Choose a Session…"), this, [this] { openClaudeCode({QStringLiteral("--resume")}); });
        menu.exec(m_more->mapToGlobal(QPoint(0, m_more->height())));
        return;
    }
    for (const QJsonValue &option : std::as_const(m_options)) {
        const QString category = option[u"category"].toString();
        if (category != u"mode" && category != u"model" && option[u"type"].toString() == u"select")
            fillOption(menu.addMenu(menuText(option[u"name"].toString())), option.toObject());
    }
    if (!m_commands.isEmpty()) {
        QMenu *commands = menu.addMenu(tr("Commands"));
        commands->setToolTipsVisible(true);
        for (const QJsonValue &command : std::as_const(m_commands)) {
            const QString name = u'/' + command[u"name"].toString();
            commands->addAction(menuText(name), this, [this, name] {
                m_input->setPlainText(name + u' ');
                m_input->moveCursor(QTextCursor::End);
                m_input->setFocus();
            })->setToolTip(QStringLiteral("<p>%1</p>").arg(command[u"description"].toString().toHtmlEscaped()));
        }
    }
    if (!menu.isEmpty())
        menu.addSeparator();
    if (agent && !agent->keyVariable.isEmpty())
        menu.addAction(tr("API Key…"), this, &ChatPanel::askForKey);
    menu.addAction(tr("Sign In…"), this, [this] { showSignIn({}); })->setEnabled(m_client && !m_signIns.isEmpty() && !m_working);
    if (m_client && m_abilities[u"auth"][u"logout"].isObject())
        menu.addAction(tr("Sign Out"), this, [this] {
            m_client->request(QStringLiteral("logout"), {}, [this](const QJsonValue &, const AcpClient::Error *error) {
                const QString text = error ? error->message : tr("You are signed out.");
                if (!error)
                    newConversation();
                note(text);
            });
        })->setEnabled(!m_working);
    menu.exec(m_more->mapToGlobal(QPoint(0, m_more->height())));
}

// ---- Helpers ----

QString ChatPanel::patch(const QString &name, const QString &before, const QString &now)
{
    const auto lines = [](const QString &text) {
        QStringList out = text.isEmpty() ? QStringList() : text.split(u'\n');
        if (!out.isEmpty() && out.last().isEmpty())
            out.removeLast();
        return out;
    };
    const QStringList was = lines(before), is = lines(now);
    QString out = QStringLiteral("diff --git a/%1 b/%1\n--- a/%1\n+++ b/%1\n").arg(name);
    const QList<LineChange> changes = compareLines(was, is);
    constexpr int around = 3;
    for (qsizetype first = 0; first < changes.size();) {
        // Those that are close together share the lines between them.
        qsizetype last = first;
        while (last + 1 < changes.size() && changes[last + 1].oldStart - changes[last].oldStart - changes[last].oldCount <= 2 * around)
            ++last;
        const int lead = qMin(around, changes[first].oldStart), from = changes[first].oldStart - lead;
        const int until = qMin(int(was.size()), changes[last].oldStart + changes[last].oldCount + around);
        QString body;
        int line = from, added = 0, removed = 0;
        const auto same = [&](int to) {
            for (; line < to; ++line)
                body += u' ' + was[line] + u'\n';
        };
        for (qsizetype i = first; i <= last; ++i) {
            const LineChange &change = changes[i];
            same(change.oldStart);
            for (int n = 0; n < change.oldCount; ++n)
                body += u'-' + was[line++] + u'\n';
            for (int n = 0; n < change.count; ++n)
                body += u'+' + is[change.start + n] + u'\n';
            removed += change.oldCount;
            added += change.count;
        }
        same(until);
        const int count = until - from;
        out += QStringLiteral("@@ -%1,%2 +%3,%4 @@\n").arg(from + 1).arg(count).arg(changes[first].start - lead + 1).arg(count - removed + added) + body;
        first = last + 1;
    }
    return out;
}
