#include "publishdialog.h"

#include "accounts.h"
#include "forge.h"
#include "icons.h"
#include "mainwindow.h"
#include "plugins.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

PublishDialog::PublishDialog(const QString &folder, QWidget *parent)
    : QDialog(parent), m_form(new QFormLayout), m_place(new QComboBox), m_name(new QLineEdit), m_private(new QCheckBox(tr("Only I and people I choose can see it"))),
      m_address(new QLineEdit), m_code(new QLabel), m_note(new QLabel)
{
    setWindowTitle(tr("Push to a Server"));
    m_place->setObjectName(QStringLiteral("place"));
    m_name->setObjectName(QStringLiteral("name"));
    m_private->setObjectName(QStringLiteral("private"));
    m_address->setObjectName(QStringLiteral("address"));
    m_code->setObjectName(QStringLiteral("code"));
    m_note->setObjectName(QStringLiteral("note"));
    auto *about = new QLabel(tr("This project is not on a server yet. Where should it go?"));
    about->setWordWrap(true);
    m_place->addItem(Icons::get(Icons::Globe), tr("New repository on GitHub"));
    m_place->addItem(Icons::get(Icons::Globe), tr("New repository on GitLab"));
    m_place->addItem(Icons::get(Icons::Branch), tr("Address of an empty repository"));
    // The services do not allow all that a folder can be called.
    static const QRegularExpression others(QStringLiteral("[^A-Za-z0-9._-]+")), ends(QStringLiteral("^[-.]+|[-.]+$"));
    m_name->setText(QDir(folder).dirName().replace(others, QStringLiteral("-")).remove(ends));
    m_private->setChecked(true);
    m_address->setPlaceholderText(QStringLiteral("https://example.com/me/project.git"));

    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_form->setVerticalSpacing(10);
    m_form->addRow(tr("Push to:"), m_place);
    m_form->addRow(tr("Name:"), m_name);
    m_form->addRow(tr("Private:"), m_private);
    m_form->addRow(tr("Address:"), m_address);

    QFont big = m_code->font();
    big.setPointSizeF(big.pointSizeF() * 1.8);
    big.setBold(true);
    m_code->setFont(big);
    m_code->setAlignment(Qt::AlignCenter);
    m_code->setTextFormat(Qt::PlainText);
    m_code->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setWordWrap(true);
    m_note->setMinimumHeight(3 * m_note->fontMetrics().lineSpacing());
    m_note->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_go = buttons->addButton(QString(), QDialogButtonBox::ActionRole);
    m_go->setObjectName(QStringLiteral("go"));
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_go, &QPushButton::clicked, this, &PublishDialog::go);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(12);
    layout->addWidget(about);
    layout->addLayout(m_form);
    layout->addWidget(m_code);
    layout->addWidget(m_note, 1);
    layout->addWidget(buttons);
    resize(500, 290);
    // Return is for this one only.
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(button == m_go);
    m_go->setDefault(true);

    connect(m_place, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_signingIn.isEmpty()) {
            Accounts::instance()->cancel();
            endSignIn();
        }
        m_error.clear();
        updateState();
    });
    for (QLineEdit *edit : {m_name, m_address})
        connect(edit, &QLineEdit::textChanged, this, [this] {
            m_error.clear();
            updateState();
        });
    Accounts *accounts = Accounts::instance();
    connect(accounts, &Accounts::codeReady, this, [this](const QString &host, const QString &code, const QUrl &page) {
        if (host != m_signingIn)
            return;
        m_codePage = page;
        m_code->setText(code);
        updateState();
    });
    connect(accounts, &Accounts::finished, this, [this](const QString &host, const QString &error, const QString &) {
        if (host != m_signingIn)
            return;
        endSignIn();
        m_error = error;
        updateState();
    });
    connect(accounts, &Accounts::changed, this, &PublishDialog::updateState);
    // The service the user has an account of comes first.
    if (accounts->user(QStringLiteral("github.com")).isEmpty() && !accounts->user(QStringLiteral("gitlab.com")).isEmpty())
        m_place->setCurrentIndex(GitLab);
    updateState();
}

PublishDialog::~PublishDialog()
{
    if (!m_signingIn.isEmpty())
        Accounts::instance()->cancel();
}

PublishDialog::Place PublishDialog::place() const
{
    return Place(m_place->currentIndex());
}

QString PublishDialog::host() const
{
    return place() == GitHub ? QStringLiteral("github.com") : QStringLiteral("gitlab.com");
}

QString PublishDialog::name() const
{
    return place() == GitHub ? QStringLiteral("GitHub") : QStringLiteral("GitLab");
}

bool PublishDialog::isInstalled() const
{
    return Plugins::isInstalled(place() == GitHub ? QStringLiteral("github") : QStringLiteral("gitlab"));
}

void PublishDialog::updateState()
{
    const bool service = place() != Address;
    m_form->setRowVisible(m_name, service);
    m_form->setRowVisible(m_private, service);
    m_form->setRowVisible(m_address, !service);
    m_code->setVisible(!m_code->text().isEmpty());
    const QString user = service ? Accounts::instance()->user(host()) : QString();
    QString note;
    bool can = true;
    if (!service) {
        const QString address = m_address->text().trimmed();
        can = !address.isEmpty() && !address.startsWith(u'-');
        m_go->setText(tr("Push"));
        note = tr("Create an empty repository on the server first, without a readme file.");
    } else if (!m_code->text().isEmpty()) {
        m_go->setText(tr("Copy Code and Open %1").arg(name()));
        note = tr("Enter this code on %1 and allow Fide to use your account. Never enter a code that somebody else sent you.").arg(name());
    } else if (!m_signingIn.isEmpty()) {
        m_go->setText(tr("Sign In…"));
        note = tr("Asking %1…").arg(name());
        can = false;
    } else if (user.isEmpty()) {
        m_go->setText(tr("Sign In…"));
        note = tr("Sign in to %1, so that Fide can create the repository.").arg(name());
        if (!isInstalled())
            note += u' ' + tr("This also installs the %1 plugin.").arg(name());
    } else {
        static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9._-]{0,99}$"));
        m_go->setText(tr("Create and Push"));
        can = valid.match(m_name->text()).hasMatch();
        note = !can ? tr("Use letters, digits, dashes, dots and underscores for the name.")
                    : tr("This creates %1/%2 on %3 and pushes your commits to it.").arg(user, m_name->text(), name());
        if (can && !isInstalled())
            note += u' ' + tr("This also installs the %1 plugin.").arg(name());
    }
    if (m_busy)
        note = tr("Creating the repository…");
    else if (!m_error.isEmpty())
        note = m_error;
    m_note->setText(note);
    m_go->setEnabled(can && !m_busy);
    for (QWidget *widget : std::initializer_list<QWidget *>{m_place, m_name, m_private})
        widget->setEnabled(!m_busy);
}

void PublishDialog::go()
{
    if (place() == Address) {
        const QString address = m_address->text().trimmed();
        accept();
        emit ready(address);
        return;
    }
    if (!m_code->text().isEmpty()) {
        QGuiApplication::clipboard()->setText(m_code->text());
        ForgePage::openUrl(m_codePage);
        return;
    }
    m_error.clear();
    if (!isInstalled()) {
        Plugins::install({place() == GitHub ? QStringLiteral("github") : QStringLiteral("gitlab")});
        MainWindow::pluginsChanged();
    }
    Accounts::instance()->user(host()).isEmpty() ? signIn() : create();
}

void PublishDialog::signIn()
{
    m_signingIn = host();
    updateState();
    Accounts::instance()->signIn(m_signingIn);
}

void PublishDialog::endSignIn()
{
    m_signingIn.clear();
    m_codePage.clear();
    m_code->clear();
}

void PublishDialog::create()
{
    m_busy = true;
    updateState();
    const bool onGitHub = place() == GitHub, hidden = m_private->isChecked();
    QJsonObject json{{QStringLiteral("name"), m_name->text()}};
    if (onGitHub) {
        json[u"private"] = hidden;
    } else {
        json[u"path"] = m_name->text();
        json[u"visibility"] = hidden ? QStringLiteral("private") : QStringLiteral("public");
    }
    Accounts::instance()->ask(host(), onGitHub ? QStringLiteral("/user/repos") : QStringLiteral("/projects"),
                              [self = QPointer(this)](int status, const QByteArray &answer) {
                                  if (self)
                                      self->created(status, answer);
                              },
                              "application/json", QJsonDocument(json).toJson(QJsonDocument::Compact));
}

void PublishDialog::created(int status, const QByteArray &answer)
{
    m_busy = false;
    const QJsonObject json = QJsonDocument::fromJson(answer).object();
    const QString address = json[place() == GitHub ? u"clone_url" : u"http_url_to_repo"].toString();
    if (status == 201 && address.startsWith(u"https://")) {
        accept();
        emit ready(address);
        return;
    }
    // GitHub has a list of errors, GitLab a text or a list for each field.
    QStringList why;
    for (const QJsonValue &error : json[u"errors"].toArray())
        why << error[u"message"].toString();
    const QJsonObject fields = json[u"message"].toObject();
    for (auto it = fields.begin(); it != fields.end(); ++it)
        for (const QJsonValue &error : it.value().toArray())
            if (const QString text = it.key() + u' ' + error.toString(); !why.contains(text))
                why << text;
    why.removeAll(QString());
    if (why.isEmpty())
        why << json[u"message"].toString();
    m_error = status == 0 ? tr("There is no connection to the server.")
        : status == 401   ? tr("%1 does not accept the sign-in any more. Sign out on its page in the Git panel, and sign in again.").arg(name())
                          : tr("%1 did not create the repository: %2").arg(name(), why.join(QStringLiteral(", ")).left(300));
    updateState();
}
