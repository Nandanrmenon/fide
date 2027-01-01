#include "clonedialog.h"

#include "accounts.h"
#include "forge.h"
#include "icons.h"
#include "listrows.h"
#include "mainwindow.h"
#include "plugins.h"
#include "settings.h"
#include "signindialog.h"
#include "tools.h"

#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

CloneDialog::CloneDialog(QWidget *parent)
    : QDialog(parent), m_address(new QLineEdit), m_filter(new QComboBox), m_list(new QListWidget), m_empty(new QLabel), m_gitHub(new QToolButton), m_gitLab(new QToolButton), m_name(new QLineEdit), m_location(new QLineEdit), m_browse(new QPushButton(tr("Browse…"))),
      m_note(new QLabel), m_progress(new QProgressBar)
{
    setWindowTitle(tr("Clone Repository"));
    m_address->setObjectName(QStringLiteral("address"));
    m_name->setObjectName(QStringLiteral("name"));
    m_location->setObjectName(QStringLiteral("location"));
    m_note->setObjectName(QStringLiteral("note"));
    m_address->setPlaceholderText(tr("Search repositories, or paste an address"));
    m_address->setClearButtonEnabled(true);
    m_address->installEventFilter(this);
    m_filter->setObjectName(QStringLiteral("filter"));
    m_filter->setToolTip(tr("Which repositories to list"));
    m_filter->addItems({tr("All"), tr("Only Mine"), QStringLiteral("GitHub"), QStringLiteral("GitLab")});
    m_list->setObjectName(QStringLiteral("found"));
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_empty->setObjectName(QStringLiteral("empty"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_empty->setTextFormat(Qt::PlainText);
    m_empty->setForegroundRole(QPalette::PlaceholderText);
    m_gitHub->setText(tr("Sign In to GitHub…"));
    m_gitLab->setText(tr("Sign In to GitLab…"));
    connect(m_gitHub, &QToolButton::clicked, this, [this] { signIn(QStringLiteral("github.com")); });
    connect(m_gitLab, &QToolButton::clicked, this, [this] { signIn(QStringLiteral("gitlab.com")); });
    auto *accounts = new QHBoxLayout;
    for (QToolButton *button : {m_gitHub, m_gitLab}) {
        button->setIcon(Icons::get(Icons::Globe));
        button->setIconSize({16, 16});
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setAutoRaise(true);
        accounts->addWidget(button);
    }
    accounts->addStretch();
    const QStringList recent = Settings::recentProjects();
    m_location->setText(QDir::toNativeSeparators(recent.isEmpty() ? QDir::homePath() : QFileInfo(recent.first()).path()));
    connect(m_browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Clone Into"), m_location->text());
        if (!path.isEmpty())
            m_location->setText(QDir::toNativeSeparators(path));
    });
    auto *locationRow = new QHBoxLayout;
    locationRow->addWidget(m_location, 1);
    locationRow->addWidget(m_browse);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(10);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Location:"), locationRow);

    m_note->setTextFormat(Qt::PlainText); // it may be from the server
    m_note->setWordWrap(true);
    m_note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_note->setMinimumHeight(3 * m_note->fontMetrics().lineSpacing());
    m_note->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_progress->setTextVisible(false);
    QSizePolicy policy = m_progress->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    m_progress->setSizePolicy(policy);
    m_progress->hide();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_clone = buttons->addButton(tr("Clone"), QDialogButtonBox::ActionRole);
    m_clone->setObjectName(QStringLiteral("clone"));
    connect(buttons, &QDialogButtonBox::rejected, this, &CloneDialog::reject);
    connect(m_clone, &QPushButton::clicked, this, [this] {
        m_target = folder();
        clone({});
    });

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(12);
    auto *searchRow = new QHBoxLayout;
    searchRow->addWidget(m_address, 1);
    searchRow->addWidget(m_filter);
    layout->addLayout(searchRow);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_empty, 1);
    layout->addLayout(accounts);
    layout->addLayout(form);
    layout->addWidget(m_progress);
    layout->addWidget(m_note);
    layout->addWidget(buttons);
    resize(600, 600);
    // Return is for this one only.
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(button == m_clone);
    m_clone->setDefault(true);

    const auto chosen = [this] {
        if (!m_name->isModified()) // what the user wrote stays
            m_name->setText(nameOf(url()));
        updateState();
    };
    connect(m_list, &QListWidget::itemSelectionChanged, this, chosen);
    connect(m_list, &QListWidget::itemActivated, this, [this] { m_clone->click(); });
    connect(m_address, &QLineEdit::textChanged, this, [this, chosen] {
        ++m_search; // what was searched before does not matter now
        m_waiting = 0;
        m_found.removeIf([](const Found &one) { return !one.mine; });
        m_list->clearSelection();
        showFound();
        m_searchTimer.start();
        chosen();
    });
    connect(m_filter, &QComboBox::currentIndexChanged, this, [this, chosen] {
        ++m_search;
        m_waiting = 0;
        showFound();
        m_searchTimer.start(); // for what was left out before
        chosen();
    });
    m_searchTimer.setSingleShot(true);
    m_searchTimer.setInterval(400);
    connect(&m_searchTimer, &QTimer::timeout, this, &CloneDialog::search);
    connect(Accounts::instance(), &Accounts::changed, this, &CloneDialog::readAccounts);
    for (QLineEdit *edit : {m_name, m_location})
        connect(edit, &QLineEdit::textChanged, this, &CloneDialog::updateState);
    connect(&m_runner, &ProcessRunner::output, this, [this](const QString &text) {
        static const QRegularExpression progress(QStringLiteral("(Counting objects|Compressing objects|Receiving objects|Resolving deltas|Updating files): +(\\d+)%"));
        m_output = (m_output + text).right(20000);
        QRegularExpressionMatch last;
        for (auto it = progress.globalMatch(text); it.hasNext();)
            last = it.next();
        if (!last.hasMatch())
            return;
        m_progress->setRange(0, 100);
        m_progress->setValue(last.captured(2).toInt());
        m_note->setText(last.captured(1) == u"Receiving objects" ? tr("Downloading…") : last.captured(1) == u"Updating files" ? tr("Writing the files…") : tr("Preparing…"));
    });
    connect(&m_runner, &ProcessRunner::finished, this, &CloneDialog::finished);

    // Most likely it was just copied on the website.
    const QString copied = QGuiApplication::clipboard()->text().trimmed();
    if (Forge::parse(address(copied)).kind != Forge::None && !copied.contains(u'\n'))
        m_address->setText(copied);
    readAccounts();
    updateState();
    m_address->setFocus();
    m_address->selectAll();
}

CloneDialog::~CloneDialog()
{
    m_runner.disconnect(this);
    if (m_runner.isRunning()) { // Fide is quitting
        QEventLoop loop;
        connect(&m_runner, &ProcessRunner::finished, &loop, &QEventLoop::quit);
        m_runner.stop();
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
        if (!m_runner.isRunning())
            removeRest();
    }
}

bool CloneDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_address && event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Down && m_list->count()) {
        m_list->setFocus();
        m_list->setCurrentRow(0);
        return true;
    }
    return QDialog::eventFilter(watched, event);
}

// ---- Finding one ----

bool CloneDialog::isAddress(const QString &text)
{
    static const QRegularExpression other(QStringLiteral("^([a-z+]+://|[^/\\s]+:|/|\\.{1,2}/|\\\\)\\S"));
    const QString out = address(text);
    return out != text.trimmed() || other.match(out).hasMatch();
}

QString CloneDialog::url() const
{
    const QList<QListWidgetItem *> chosen = m_list->selectedItems();
    return chosen.isEmpty() ? isAddress(m_address->text()) ? address(m_address->text()) : QString() : chosen.first()->data(Qt::UserRole).toString();
}

void CloneDialog::signIn(const QString &host)
{
    if (!Forge::parse(QStringLiteral("https://%1/a/b").arg(host)).isInstalled()) {
        Plugins::install({host.section(u'.', 0, 0)});
        MainWindow::pluginsChanged();
    }
    if (Accounts::instance()->user(host).isEmpty())
        SignInDialog(host, this).exec();
    readAccounts();
}

void CloneDialog::readAccounts()
{
    ++m_search;
    m_waiting = 0;
    m_problem.clear();
    m_found.clear();
    const auto isReady = [](const char *host) {
        const Forge server = Forge::parse(QStringLiteral("https://%1/a/b").arg(QLatin1StringView(host)));
        return server.isInstalled() && server.isSignedIn();
    };
    const bool gitHub = isReady("github.com"), gitLab = isReady("gitlab.com");
    m_gitHub->setVisible(!gitHub);
    m_gitLab->setVisible(!gitLab);
    m_gitHub->setToolTip(tr("Lists your repositories. This also installs the GitHub plugin if it is not there."));
    m_gitLab->setToolTip(tr("Lists your projects. This also installs the GitLab plugin if it is not there."));
    if (gitHub)
        read(QStringLiteral("github.com"), QStringLiteral("/user/repos?per_page=100&sort=pushed"), true, m_search);
    if (gitLab)
        read(QStringLiteral("gitlab.com"), QStringLiteral("/projects?membership=true&simple=true&per_page=100&order_by=last_activity_at"), true, m_search);
    showFound();
    if (!m_address->text().isEmpty())
        m_searchTimer.start();
}

// All others, and those beyond the first hundred of the user.
void CloneDialog::search()
{
    const QString text = m_address->text().trimmed();
    if (text.size() < 3 || isAddress(text) || m_busy)
        return;
    const QString words = QString::fromLatin1(QUrl::toPercentEncoding(text));
    if (!m_gitHub->isVisibleTo(this) && isWanted(QStringLiteral("github.com"), false))
        read(QStringLiteral("github.com"), QStringLiteral("/search/repositories?per_page=30&q=") + words, false, m_search);
    if (!m_gitLab->isVisibleTo(this) && isWanted(QStringLiteral("gitlab.com"), false))
        read(QStringLiteral("gitlab.com"), QStringLiteral("/projects?simple=true&per_page=30&order_by=star_count&search=") + words, false, m_search);
    showFound();
}

void CloneDialog::read(const QString &host, const QString &path, bool mine, int search)
{
    ++m_waiting;
    Accounts::instance()->ask(host, path, [self = QPointer(this), host, mine, search](int status, const QByteArray &answer) {
        // The user's own ones are useful whatever is searched for meanwhile.
        if (!self || (!mine && search != self->m_search))
            return;
        if (search == self->m_search)
            --self->m_waiting;
        const QString service = host == u"github.com" ? QStringLiteral("GitHub") : QStringLiteral("GitLab");
        if (status != 200)
            self->m_problem = status ? tr("%1 did not answer as expected (%2).").arg(service).arg(status) : tr("There is no connection to %1.").arg(service);
        const QJsonDocument json = QJsonDocument::fromJson(answer);
        for (const QJsonValue &one : json.isArray() ? json.array() : json[u"items"].toArray()) {
            Found found{one[u"full_name"].toString(one[u"path_with_namespace"].toString()), one[u"clone_url"].toString(one[u"http_url_to_repo"].toString()), service, host, mine};
            if (!found.address.startsWith(u"https://") || std::any_of(self->m_found.begin(), self->m_found.end(), [&](const Found &other) { return other.address == found.address; }))
                continue;
            if (one[u"private"].toBool())
                found.about += QStringLiteral(" · ") + tr("private");
            if (const QString about = one[u"description"].toString().simplified(); !about.isEmpty())
                found.about += QStringLiteral(" · ") + about.left(200);
            self->m_found << found;
        }
        self->showFound();
    });
}

bool CloneDialog::isWanted(const QString &host, bool mine) const
{
    const int filter = m_filter->currentIndex();
    return filter == All || (filter == Mine && mine) || (filter == GitHub && host == u"github.com") || (filter == GitLab && host == u"gitlab.com");
}

void CloneDialog::showFound()
{
    const QString text = m_address->text().trimmed(), chosen = m_list->selectedItems().isEmpty() ? QString() : url();
    // The address of a repository is no reason to hide the others.
    const QString filter = text.contains(u':') || text.startsWith(u'/') ? QString() : text;
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    for (const bool mine : {true, false})
        for (const Found &one : std::as_const(m_found)) {
            if (one.mine != mine || !isWanted(one.host, mine) || (mine && !one.name.contains(filter, Qt::CaseInsensitive)))
                continue;
            auto *item = new QListWidgetItem(Icons::get(mine ? Icons::Branch : Icons::Globe), one.name, m_list);
            item->setData(RowDelegate::DetailRole, one.about);
            item->setData(Qt::UserRole, one.address);
            item->setToolTip(one.address);
            if (one.address == chosen)
                item->setSelected(true);
        }
    m_list->setVisible(m_list->count());
    m_empty->setVisible(!m_list->count());
    m_empty->setText(m_waiting > 0                                                       ? tr("Searching…")
                         : !m_problem.isEmpty()                                          ? m_problem
                         : m_gitHub->isVisibleTo(this) && m_gitLab->isVisibleTo(this)    ? tr("Sign in to search your repositories and others, or paste an address above.")
                                                                                         : tr("Nothing was found."));
}

// ---- Cloning ----

QString CloneDialog::address(const QString &text)
{
    QString out = text.trimmed();
    if (out.startsWith(u"git clone "))
        out = out.mid(10).trimmed();
    static const QRegularExpression brief(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9-]*/[A-Za-z0-9._-]+$"));
    if (brief.match(out).hasMatch())
        return QStringLiteral("https://github.com/") + out;
    if (out.startsWith(u"github.com/") || out.startsWith(u"gitlab.com/"))
        out.prepend(QStringLiteral("https://"));
    if (!out.startsWith(u"https://"))
        return out;
    // A page in the repository, such as a folder or an issue.
    const Forge forge = Forge::parse(out);
    if (forge.kind == Forge::GitHub) {
        static const QRegularExpression page(QStringLiteral("^(https://[^/]+/[^/?#]+/[^/?#]+)[/?#].*$"));
        out.replace(page, QStringLiteral("\\1"));
    } else if (forge.kind == Forge::GitLab) {
        static const QRegularExpression page(QStringLiteral("(/-/|[?#]).*$"));
        out.remove(page);
    }
    return out;
}

QString CloneDialog::nameOf(const QString &address)
{
    QString out = address;
    while (out.endsWith(u'/') || out.endsWith(u'\\'))
        out.chop(1);
    if (out.endsWith(u".git"))
        out.chop(4);
    static const QRegularExpression before(QStringLiteral("^.*[/\\\\:]"));
    return out.remove(before);
}

QString CloneDialog::folder() const
{
    return QDir::cleanPath(QDir(QDir::fromNativeSeparators(m_location->text())).filePath(m_name->text()));
}

void CloneDialog::updateState()
{
    static const QRegularExpression valid(QStringLiteral("^(?!\\.{1,2}$)(?! )[^/\\\\:*?\"<>|\\x00-\\x1f]+(?<! )$"));
    const QString location = QDir::fromNativeSeparators(m_location->text());
    QString problem;
    if (Tools::find(QStringLiteral("git")).isEmpty())
        problem = tr("This needs Git, which was not found.");
    else if (url().isEmpty() && m_address->text().trimmed().isEmpty())
        problem = tr("Choose a repository, or paste its address. For one on GitHub, owner/name is enough.");
    else if (url().isEmpty())
        problem = tr("Choose a repository from the list, or paste its address.");
    else if (!valid.match(m_name->text()).hasMatch())
        problem = tr("Enter a name for the folder.");
    else if (!QDir::isAbsolutePath(location) || !QFileInfo(location).isDir())
        problem = tr("The location does not exist.");
    else if (QFileInfo::exists(folder()))
        problem = tr("There is already something called %1 there.").arg(m_name->text());
    if (!m_busy)
        m_note->setText(problem);
    m_clone->setEnabled(!m_busy && problem.isEmpty());
    for (QWidget *widget : std::initializer_list<QWidget *>{m_address, m_filter, m_list, m_gitHub, m_gitLab, m_name, m_location, m_browse})
        widget->setEnabled(!m_busy);
}

void CloneDialog::clone(const QString &token)
{
    const QString from = url();
    const Forge server = Forge::parse(from);
    m_usedToken = !token.isEmpty();
    m_output.clear();
    // Git's messages are not translated, so that they are recognized.
    QMap<QString, QString> variables = {{QStringLiteral("LANGUAGE"), QStringLiteral("en")}, {QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")}};
    QStringList arguments;
    if (m_usedToken) {
        arguments = Accounts::gitArguments(server.host);
        variables[QStringLiteral("FIDE_TOKEN")] = token;
    }
    if (server.canSignIn()) // where passwords do not work
        variables[QStringLiteral("GIT_ASKPASS")] = QString(); // no window that asks for one
    arguments << QStringLiteral("clone") << QStringLiteral("--progress") << QStringLiteral("--") << from << m_target;
    m_busy = true;
    updateState();
    m_note->setText(tr("Connecting…"));
    m_progress->setRange(0, 0);
    m_progress->show();
    if (const QString error = m_runner.start(QStringLiteral("git"), arguments, QFileInfo(m_target).path(), variables); !error.isEmpty()) {
        m_output = error;
        finished(-1, false);
    }
}

void CloneDialog::finished(int code, bool stopped)
{
    if (code == 0 && !stopped) {
        m_busy = false;
        return accept();
    }
    removeRest();
    const Forge server = Forge::parse(url());
    static const QRegularExpression refused(QStringLiteral("could not read (Username|Password)|Authentication failed|Repository not found|returned error: 40[134]|project you were looking for"));
    const bool account = refused.match(m_output).hasMatch() && url().startsWith(u"https://");
    if (!stopped && account && !m_usedToken && server.isInstalled() && server.isSignedIn()) {
        // What works without Fide's account does not use it.
        Accounts::instance()->token(server.host, [self = QPointer(this)](const QString &token) {
            if (!self || !self->m_busy)
                return;
            if (!token.isEmpty())
                return self->clone(token);
            self->m_usedToken = true; // there is none
            self->finished(-1, false);
        });
        return;
    }
    m_busy = false;
    m_progress->hide();
    updateState();
    if (stopped) {
        m_note->setText(tr("Stopped."));
        return;
    }
    QStringList errors;
    for (const QString &line : m_output.split(u'\n'))
        if (line.startsWith(u"fatal: ") || line.startsWith(u"remote: ") || line.startsWith(u"error: ") || line.startsWith(u"ssh: ") || line.contains(u"Permission denied")
            || line.contains(u"Host key verification failed"))
            errors << line.trimmed();
    QString text = errors.isEmpty() ? m_output.trimmed().right(500) : errors.join(u'\n').left(500);
    if (m_output.contains(u"Host key verification failed"))
        text += u'\n' + tr("Connect to the server once in a terminal with ssh, or use the address that starts with https.");
    else if (account && server.isSignedIn())
        text = tr("%1 has no such repository, or your account may not see it.").arg(server.name());
    else if (account && server.canSignIn())
        text = tr("%1 has no such repository that everyone can see. If it is a private one, sign in first.").arg(server.name());
    else if (account)
        text += u'\n' + tr("Is the address right? A private repository needs a password that git knows.");
    m_note->setText(text);
}

// Git does this itself, unless it was ended by force.
void CloneDialog::removeRest()
{
    if (!m_target.isEmpty() && QFileInfo(m_target).isDir())
        QDir(m_target).removeRecursively();
}

void CloneDialog::reject()
{
    if (!m_busy)
        return QDialog::reject();
    if (m_runner.isRunning())
        return m_runner.stop(); // and the dialog stays
    m_busy = false; // it was waiting for the password store
    m_progress->hide();
    updateState();
}
