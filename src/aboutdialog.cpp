#include "aboutdialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSysInfo>
#include <QVBoxLayout>

AboutDialog::AboutDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("About Fide"));
    auto *icon = new QLabel;
    icon->setPixmap(QIcon(QStringLiteral(":/fide.svg")).pixmap(QSize(72, 72), devicePixelRatio()));
    auto *title = new QLabel(QStringLiteral("Fide"));
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 1.8);
    big.setBold(true);
    title->setFont(big);
    auto *about = new QLabel(tr("A simple editor that plugins turn into your IDE"));
    about->setWordWrap(true);

    auto *versions = new QLabel(details());
    versions->setObjectName(QStringLiteral("details"));
    versions->setTextFormat(Qt::PlainText);
    versions->setWordWrap(true);
    versions->setForegroundRole(QPalette::PlaceholderText);
    versions->setTextInteractionFlags(Qt::TextSelectableByMouse);

    const auto link = [](const char *address, const QString &text) { return QStringLiteral("<a href=\"%1\">%2</a>").arg(QLatin1String(address), text); };
    auto *license = new QLabel(tr("Fide is free and open source, under the %1. It comes without any warranty. It is made with Qt, which is used under the %2.")
                                   .arg(link("https://www.gnu.org/licenses/gpl-3.0.html", QStringLiteral("GNU GPL 3")),
                                        link("https://www.gnu.org/licenses/lgpl-3.0.html", QStringLiteral("GNU LGPL 3"))));
    auto *links = new QLabel(QStringList{link("https://fide.blatfiron.com", tr("Website")), link("https://github.com/Nandanrmenon/fide", tr("Source Code")),
                                         link("https://github.com/Nandanrmenon/fide/issues", tr("Report a Problem"))}
                                 .join(QStringLiteral(" &nbsp;·&nbsp; ")));
    links->setObjectName(QStringLiteral("links"));
    for (QLabel *label : {license, links}) {
        label->setTextFormat(Qt::RichText);
        label->setWordWrap(true);
        label->setOpenExternalLinks(true);
        label->setTextInteractionFlags(Qt::TextBrowserInteraction); // with the keyboard too
    }

    auto *text = new QVBoxLayout;
    text->setSpacing(10);
    auto *names = new QVBoxLayout;
    names->setSpacing(2);
    names->addWidget(title);
    names->addWidget(about);
    text->addLayout(names);
    text->addWidget(versions);
    text->addWidget(license);
    text->addWidget(links);
    auto *top = new QHBoxLayout;
    top->setSpacing(20);
    top->addWidget(icon, 0, Qt::AlignTop);
    top->addLayout(text, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QPushButton *copy = buttons->addButton(tr("Copy Details"), QDialogButtonBox::ActionRole);
    copy->setObjectName(QStringLiteral("copy"));
    copy->setAutoDefault(false);
    copy->setToolTip(tr("For a report about a problem"));
    connect(copy, &QPushButton::clicked, this, [] { QApplication::clipboard()->setText(details()); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 24, 24, 16);
    layout->setSpacing(20);
    layout->addLayout(top);
    layout->addStretch(1);
    layout->addWidget(buttons);
    resize(480, layout->totalHeightForWidth(480));
    buttons->button(QDialogButtonBox::Close)->setDefault(true);
    buttons->button(QDialogButtonBox::Close)->setFocus();
}

QString AboutDialog::details()
{
    return tr("Version %1").arg(QApplication::applicationVersion())
           + QStringLiteral("\nQt %1\n%2 (%3)").arg(QLatin1String(qVersion()), QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
}
