#include "signindialog.h"

#include "accounts.h"
#include "forge.h"

#include <QClipboard>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

SignInDialog::SignInDialog(const QString &host, QWidget *parent) : QDialog(parent), m_host(host), m_code(new QLabel), m_note(new QLabel)
{
    const QString name = host == u"github.com" ? QStringLiteral("GitHub") : QStringLiteral("GitLab");
    setWindowTitle(tr("Sign In to %1").arg(name));
    QFont big = m_code->font();
    big.setPointSizeF(big.pointSizeF() * 1.8);
    big.setBold(true);
    m_code->setObjectName(QStringLiteral("code"));
    m_code->setFont(big);
    m_code->setMinimumHeight(QFontMetrics(big).height());
    m_code->setAlignment(Qt::AlignCenter);
    m_code->setTextFormat(Qt::PlainText);
    m_code->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setWordWrap(true);
    m_note->setText(tr("Asking %1…").arg(name));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_open = buttons->addButton(tr("Copy Code and Open %1").arg(name), QDialogButtonBox::ActionRole);
    m_open->setEnabled(false);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_open, &QPushButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(m_code->text());
        ForgePage::openUrl(m_page);
    });
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(12);
    layout->addWidget(m_code);
    layout->addWidget(m_note, 1);
    layout->addWidget(buttons);
    resize(440, 220);
    // Return is for this one only.
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(button == m_open);
    m_open->setDefault(true);

    Accounts *accounts = Accounts::instance();
    connect(accounts, &Accounts::codeReady, this, [this, name](const QString &at, const QString &code, const QUrl &page) {
        if (at != m_host)
            return;
        m_page = page;
        m_code->setText(code);
        m_note->setText(tr("Enter this code on %1 and allow Fide to use your account. Never enter a code that somebody else sent you.").arg(name));
        m_open->setEnabled(true);
    });
    connect(accounts, &Accounts::finished, this, [this, name](const QString &at, const QString &error, const QString &) {
        if (at != m_host || m_done)
            return;
        m_done = true;
        if (error.isEmpty())
            return accept();
        m_code->clear();
        m_open->setEnabled(false);
        m_note->setText(tr("Signing in to %1 did not work.\n\n%2").arg(name, error));
    });
    accounts->signIn(host);
}

SignInDialog::~SignInDialog()
{
    if (!m_done)
        Accounts::instance()->cancel();
}
