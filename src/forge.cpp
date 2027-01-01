#include "forge.h"

#include "icons.h"
#include "listrows.h"
#include "tools.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QToolButton>
#include <QUrlQuery>
#include <QVBoxLayout>

Forge Forge::parse(const QString &remote)
{
    static const QRegularExpression url(QStringLiteral("^(https?|ssh|git|git\\+ssh)://(?:[^/@]*@)?([^/:]+)(:\\d+)?/(.+)$")),
        scp(QStringLiteral("^(?:[^/@:]+@)?([^/:]+):(?!//)(.+)$")), // git@host:owner/name
        validHost(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9.-]*$"));
    Forge out;
    QString host, path, port;
    if (const auto match = url.match(remote); match.hasMatch()) {
        host = match.captured(2);
        path = match.captured(4);
        if (match.captured(1).startsWith(u"http")) // that of another protocol says nothing about the website
            port = match.captured(3);
        out.secure = match.captured(1) != u"http";
    } else if (const auto short_ = scp.match(remote); short_.hasMatch()) {
        host = short_.captured(1);
        path = short_.captured(2);
    }
    host = host.toLower();
    if (host == u"ssh.github.com" || host == u"altssh.gitlab.com" || host == u"altssh.bitbucket.org")
        host = host.section(u'.', 1);
    while (path.startsWith(u'/'))
        path.remove(0, 1);
    while (path.endsWith(u'/'))
        path.chop(1);
    if (path.endsWith(u".git"))
        path.chop(4);
    // One letter is a drive of Windows.
    if (host.size() < 2 || !validHost.match(host).hasMatch() || !path.contains(u'/') || path.startsWith(u'-'))
        return {};
    out.kind = host.contains(u"github") ? GitHub
        : host.contains(u"gitlab")      ? GitLab
        : host.contains(u"bitbucket")   ? Bitbucket
        : host.contains(u"gitea") || host.contains(u"forgejo") || host == u"codeberg.org" ? Gitea
                                                                                         : None;
    if (out.kind == None)
        return {};
    out.host = host + port;
    out.path = path;
    return out;
}

QString Forge::name() const
{
    switch (kind) {
    case GitHub: return QStringLiteral("GitHub");
    case GitLab: return QStringLiteral("GitLab");
    case Bitbucket: return QStringLiteral("Bitbucket");
    case Gitea: return host == u"codeberg.org" ? QStringLiteral("Codeberg") : QStringLiteral("Gitea");
    case None: break;
    }
    return {};
}

QString Forge::viewName(View view) const
{
    switch (view) {
    case Requests: return kind == GitLab ? ForgePage::tr("Merge Requests") : ForgePage::tr("Pull Requests");
    case Issues: return ForgePage::tr("Issues");
    case Runs: return kind == GitLab ? ForgePage::tr("Pipelines") : ForgePage::tr("Builds");
    }
    return {};
}

QUrl Forge::page(const QString &rest, const QString &query, const QString &fragment) const
{
    if (kind == None)
        return {};
    QUrl out(QStringLiteral("%1://%2").arg(secure ? QStringLiteral("https") : QStringLiteral("http"), host));
    out.setPath(u'/' + path + rest, QUrl::DecodedMode);
    if (!query.isEmpty())
        out.setQuery(query);
    if (!fragment.isEmpty())
        out.setFragment(fragment);
    return out;
}

QUrl Forge::commit(const QString &hash) const
{
    return page((kind == GitLab ? QStringLiteral("/-/commit/") : kind == Bitbucket ? QStringLiteral("/commits/") : QStringLiteral("/commit/")) + hash);
}

QUrl Forge::file(const QString &commit, const QString &file, int line) const
{
    const QString start = kind == GitLab ? QStringLiteral("/-/blob/") : kind == GitHub ? QStringLiteral("/blob/")
        : kind == Gitea                  ? QStringLiteral("/src/commit/")
                                         : QStringLiteral("/src/");
    const QString mark = line < 0 ? QString() : (kind == Bitbucket ? QStringLiteral("lines-%1") : QStringLiteral("L%1")).arg(line + 1);
    return page(start + commit + u'/' + file, {}, mark);
}

QUrl Forge::newRequest(const QString &branch) const
{
    const QString name = QString::fromLatin1(QUrl::toPercentEncoding(branch));
    switch (kind) {
    case GitHub: return page(QStringLiteral("/compare/") + branch, QStringLiteral("expand=1"));
    case GitLab: return page(QStringLiteral("/-/merge_requests/new"), QStringLiteral("merge_request%5Bsource_branch%5D=") + name);
    case Bitbucket: return page(QStringLiteral("/pull-requests/new"), QStringLiteral("source=") + name);
    case Gitea: return page(QStringLiteral("/compare/") + branch);
    case None: break;
    }
    return {};
}

QString Forge::program() const
{
    return kind == GitHub ? QStringLiteral("gh") : kind == GitLab ? QStringLiteral("glab") : QString();
}

QStringList Forge::repository() const
{
    return {QStringLiteral("-R"), kind == GitHub ? host + u'/' + path : home().toString()};
}

QStringList Forge::list(View view) const
{
    const QString noun = view == Requests ? kind == GitHub ? QStringLiteral("pr") : QStringLiteral("mr")
        : view == Issues                  ? QStringLiteral("issue")
        : kind == GitHub                  ? QStringLiteral("run")
                                          : QStringLiteral("ci");
    QStringList out = {noun, QStringLiteral("list")};
    if (kind == GitHub)
        out << QStringLiteral("--limit") << QStringLiteral("50") << QStringLiteral("--json")
            << (view == Requests     ? QStringLiteral("number,title,author,isDraft,reviewDecision,statusCheckRollup,url,updatedAt")
                    : view == Issues ? QStringLiteral("number,title,author,url,updatedAt")
                                     : QStringLiteral("displayTitle,workflowName,status,conclusion,headBranch,url,createdAt"));
    else
        out << QStringLiteral("--per-page") << QStringLiteral("50") << QStringLiteral("--output") << QStringLiteral("json");
    return out + repository();
}

QStringList Forge::changes(const QString &number) const
{
    return QStringList{kind == GitHub ? QStringLiteral("pr") : QStringLiteral("mr"), QStringLiteral("diff"), number, QStringLiteral("--color=never")}
        + repository();
}

QStringList Forge::checkOut(const QString &number) const
{
    return QStringList{kind == GitHub ? QStringLiteral("pr") : QStringLiteral("mr"), QStringLiteral("checkout"), number} + repository();
}

QStringList Forge::signIn() const
{
    return {program(), QStringLiteral("auth"), QStringLiteral("login"), QStringLiteral("--hostname"), host};
}

QList<ForgeItem> ForgeItem::parse(Forge::Kind kind, Forge::View view, const QJsonArray &json)
{
    const bool gitHub = kind == Forge::GitHub;
    QList<ForgeItem> out;
    for (const QJsonValue &value : json) {
        ForgeItem item;
        QStringList detail;
        const auto text = [&](const char16_t *key) { return value[QStringView(key)].toString(); };
        const QString time = ListRows::ago(QDateTime::fromString(text(!gitHub ? u"updated_at" : view == Forge::Runs ? u"createdAt" : u"updatedAt"), Qt::ISODate));
        item.url = QUrl(text(gitHub ? u"url" : u"web_url"));
        if (view == Forge::Runs) {
            const QString status = text(u"status"), result = gitHub && status == u"completed" ? text(u"conclusion") : status;
            item.state = result == u"success" ? Good
                : result == u"failure" || result == u"failed" || result == u"timed_out" || result == u"startup_failure" ? Bad
                : result == u"cancelled" || result == u"canceled" || result == u"skipped" || result == u"neutral" || result == u"manual" ? Other
                                                                                                                     : Running;
            item.number = QString::number(value[u"id"].toInteger());
            item.title = gitHub ? text(u"displayTitle") : ForgePage::tr("Pipeline %1").arg(item.number);
            detail << text(u"workflowName") << text(gitHub ? u"headBranch" : u"ref") << QString(result).replace(u'_', u' ') << time;
        } else {
            item.number = QString::number(value[gitHub ? u"number" : u"iid"].toInteger());
            item.title = text(u"title");
            item.state = view == Forge::Issues ? Issue : value[u"isDraft"].toBool() || value[u"draft"].toBool() ? Draft : Open;
            detail << u'#' + item.number << value[u"author"][gitHub ? u"login" : u"username"].toString() << time;
            if (item.state == Draft)
                detail << ForgePage::tr("draft");
            if (const QString review = text(u"reviewDecision"); review == u"APPROVED")
                detail << ForgePage::tr("approved");
            else if (review == u"CHANGES_REQUESTED")
                detail << ForgePage::tr("changes requested");
            bool failed = false, running = false;
            const QJsonArray checks = value[u"statusCheckRollup"].toArray();
            for (const QJsonValue &check : checks) { // of two kinds
                const QString result = check[u"conclusion"].toString(check[u"state"].toString());
                failed = failed || result == u"FAILURE" || result == u"ERROR" || result == u"TIMED_OUT";
                running = running || result.isEmpty() || result == u"PENDING";
            }
            if (!checks.isEmpty())
                detail << (failed ? ForgePage::tr("checks failed") : running ? ForgePage::tr("checks running") : ForgePage::tr("checks passed"));
        }
        detail.removeAll(QString());
        item.detail = detail.join(QStringLiteral(" · "));
        out << item;
    }
    return out;
}

// ---- The page ----

ForgePage::ForgePage(QWidget *parent)
    : QWidget(parent), m_view(new QComboBox), m_refresh(new QToolButton), m_new(new QPushButton), m_list(new QListWidget),
      m_note(new QLabel), m_signIn(new QPushButton(tr("Sign In…")))
{
    setObjectName(QStringLiteral("forge"));
    m_refresh->setIcon(Icons::get(Icons::Rotate));
    m_refresh->setIconSize({16, 16});
    m_refresh->setAutoRaise(true);
    m_refresh->setToolTip(tr("Ask again"));
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_note->setWordWrap(true);
    m_note->setAlignment(Qt::AlignCenter);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setForegroundRole(QPalette::PlaceholderText);

    auto *top = new QHBoxLayout;
    top->addWidget(m_view, 1);
    top->addWidget(m_refresh);
    auto *head = new QVBoxLayout;
    head->setContentsMargins(8, 8, 8, 8);
    head->addLayout(top);
    head->addWidget(m_new);
    m_message = new QWidget;
    auto *message = new QVBoxLayout(m_message);
    message->setContentsMargins(20, 20, 20, 20);
    message->addWidget(m_note);
    message->addWidget(m_signIn, 0, Qt::AlignCenter);
    message->addStretch();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(head);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_message, 1);

    connect(m_view, &QComboBox::currentIndexChanged, this, [this] {
        m_new->setVisible(m_view->currentIndex() == Forge::Requests);
        load();
    });
    connect(m_refresh, &QToolButton::clicked, this, &ForgePage::load);
    connect(m_new, &QPushButton::clicked, this, [this] { openUrl(m_forge.newRequest(m_branch)); });
    connect(m_signIn, &QPushButton::clicked, this, [this] { emit signInRequested(m_forge.signIn().join(u' ')); });
    connect(m_list, &QListWidget::customContextMenuRequested, this, &ForgePage::showMenu);
    connect(m_list, &QListWidget::itemActivated, this, [this](const QListWidgetItem *chosen) {
        const ForgeItem item = m_items.value(m_list->row(chosen));
        if (m_view->currentIndex() == Forge::Requests)
            showChanges(item);
        else
            openUrl(item.url);
    });
}

void ForgePage::openUrl(const QUrl &url)
{
    // An address from a server could otherwise start any program.
    if (url.scheme() == u"https" || url.scheme() == u"http")
        QDesktopServices::openUrl(url);
}

void ForgePage::setForge(const Forge &forge)
{
    if (forge == m_forge)
        return;
    m_forge = forge;
    {
        const QSignalBlocker blocker(m_view);
        m_view->clear();
        for (const Forge::View view : {Forge::Requests, Forge::Issues, Forge::Runs})
            m_view->addItem(forge.viewName(view));
    }
    m_new->setText(forge.kind == Forge::GitLab ? tr("New Merge Request…") : tr("New Pull Request…"));
    m_new->setToolTip(tr("Opens the website with this branch. Push it first."));
    m_new->show();
    m_loaded = false;
    showItems({});
    if (isVisible())
        load();
}

void ForgePage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_loaded)
        load();
}

void ForgePage::load()
{
    const int request = ++m_request;
    if (!isVisible() || m_forge.kind == Forge::None)
        return;
    m_loaded = true;
    m_items.clear();
    m_list->clear();
    const QString program = m_forge.program();
    m_view->setVisible(!program.isEmpty());
    m_refresh->setVisible(!program.isEmpty());
    if (program.isEmpty())
        return showNote(tr("Fide cannot list what is on %1 yet. The More menu has links to the website.").arg(m_forge.name()));
    if (Tools::find(program).isEmpty())
        return showNote(tr("To see them here, install the program %1 (%2) and sign in with it.")
                            .arg(program, m_forge.kind == Forge::GitHub ? QStringLiteral("https://cli.github.com")
                                                                       : QStringLiteral("https://gitlab.com/gitlab-org/cli")));
    showNote(tr("Asking %1…").arg(m_forge.name()));
    const auto view = Forge::View(m_view->currentIndex());
    run(program, m_forge.list(view), [this, request, view](bool ok, const QByteArray &output, const QByteArray &errors) {
        if (request != m_request)
            return;
        const QJsonDocument json = QJsonDocument::fromJson(output);
        if (!ok || (!json.isArray() && !output.trimmed().isEmpty())) {
            const QString text = QString::fromUtf8(errors.isEmpty() ? output : errors).trimmed().left(600);
            const bool account = text.contains(u"auth login") || text.contains(u"401") || text.contains(u"authent", Qt::CaseInsensitive);
            showNote(account ? tr("You are not signed in to %1.").arg(m_forge.name()) : tr("%1 could not be asked.\n\n%2").arg(m_forge.name(), text), account);
            return;
        }
        showItems(ForgeItem::parse(m_forge.kind, view, json.array()));
    });
}

void ForgePage::showItems(const QList<ForgeItem> &items)
{
    m_items = items;
    m_list->clear();
    for (const ForgeItem &item : items) {
        const Icons::Shape shape = item.state == ForgeItem::Open ? Icons::Request
            : item.state == ForgeItem::Draft                     ? Icons::DraftRequest
            : item.state == ForgeItem::Issue                     ? Icons::Issue
            : item.state == ForgeItem::Good                      ? Icons::Check
            : item.state == ForgeItem::Bad                       ? Icons::Cross
            : item.state == ForgeItem::Running                   ? Icons::Restart
                                                                 : Icons::Home;
        auto *row = new QListWidgetItem(Icons::get(shape), item.title.simplified(), m_list);
        row->setData(RowDelegate::DetailRole, item.detail);
        row->setData(Qt::AccessibleDescriptionRole, item.detail);
        row->setToolTip(QStringLiteral("<p>%1</p>").arg(item.title.toHtmlEscaped()));
    }
    showNote(items.isEmpty() ? tr("There is nothing open.") : QString());
}

void ForgePage::showNote(const QString &text, bool signIn)
{
    m_note->setText(text);
    m_message->setVisible(!text.isEmpty());
    m_list->setVisible(text.isEmpty());
    m_signIn->setVisible(signIn);
}

void ForgePage::showChanges(const ForgeItem &item)
{
    run(m_forge.program(), m_forge.changes(item.number), [this, item](bool ok, const QByteArray &output, const QByteArray &errors) {
        emit patchRead(u'#' + item.number, QString::fromUtf8(ok ? output : errors));
    });
}

void ForgePage::showMenu(const QPoint &at)
{
    const QListWidgetItem *row = m_list->itemAt(at);
    if (!row)
        return;
    const ForgeItem item = m_items.value(m_list->row(row));
    QMenu menu;
    if (m_view->currentIndex() == Forge::Requests) {
        menu.addAction(tr("Show Changes"), this, [&] { showChanges(item); });
        menu.addAction(tr("Check Out"), this, [&] { emit checkOutRequested(m_forge.checkOut(item.number)); })
            ->setToolTip(tr("Switches to its branch"));
    }
    menu.addAction(tr("Open on %1").arg(m_forge.name()), this, [&] { openUrl(item.url); });
    menu.addAction(tr("Copy Link"), this, [&] { QApplication::clipboard()->setText(item.url.toString()); });
    menu.exec(m_list->viewport()->mapToGlobal(at));
}
