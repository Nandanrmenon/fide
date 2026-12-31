#include "welcomewindow.h"

#include "mainwindow.h"
#include "newprojectdialog.h"
#include "pluginsdialog.h"
#include "settings.h"
#include "shortcuts.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>

WelcomeWindow::WelcomeWindow(QWidget *parent) : QWidget(parent), m_recent(new QListWidget)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Fide"));
    resize(500, 650);

    auto *icon = new QLabel;
    icon->setPixmap(QIcon(QStringLiteral(":/fide.svg")).pixmap(128, 128));
    icon->setAlignment(Qt::AlignCenter);
    auto *title = new QLabel(QStringLiteral("Fide"));
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 2);
    big.setBold(true);
    title->setFont(big);
    title->setAlignment(Qt::AlignCenter);
    auto *subtitle = new QLabel(tr("A simple editor that plugins turn into your IDE"));
    subtitle->setAlignment(Qt::AlignCenter);

    auto *openButton = new QPushButton(tr("Open Folder…"));
    openButton->setDefault(true);
    connect(openButton, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Open Project"));
        if (!path.isEmpty())
            open(path);
    });
    connect(new QShortcut(Shortcuts::keys(QStringLiteral("file.open")), this), &QShortcut::activated, openButton, &QPushButton::click);
    connect(new QShortcut(Shortcuts::keys(QStringLiteral("file.quit")), this), &QShortcut::activated, qApp,
            &QApplication::quit);

    m_recent->setContextMenuPolicy(Qt::CustomContextMenu);
    m_recent->setSpacing(2);
    m_recent->setTextElideMode(Qt::ElideMiddle);
    m_recent->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    const auto openItem = [this](QListWidgetItem *item) {
        const QString path = item->data(Qt::UserRole).toString();
        if (!path.isEmpty())
            open(path);
    };
    connect(m_recent, &QListWidget::itemDoubleClicked, this, openItem);
    connect(new QShortcut(Qt::Key_Return, m_recent, nullptr, nullptr, Qt::WidgetShortcut),
            &QShortcut::activated, this, [this, openItem] {
                if (m_recent->currentItem())
                    openItem(m_recent->currentItem());
            });
    connect(m_recent, &QListWidget::customContextMenuRequested, this, [this, openItem](const QPoint &pos) {
        QListWidgetItem *item = m_recent->itemAt(pos);
        if (!item || item->data(Qt::UserRole).toString().isEmpty())
            return;
        QMenu menu;
        const QAction *openAction = menu.addAction(tr("Open"));
        const QAction *removeAction = menu.addAction(tr("Remove from Recent Projects"));
        const QAction *chosen = menu.exec(m_recent->viewport()->mapToGlobal(pos));
        if (chosen == openAction) {
            openItem(item);
        } else if (chosen && chosen == removeAction) {
            Settings::removeRecentProject(item->data(Qt::UserRole).toString());
            fillRecent();
        }
    });
    fillRecent();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(48, 32, 48, 32);
    layout->setSpacing(10);
    layout->addWidget(icon);
    layout->addWidget(title);
    layout->addWidget(subtitle);
    auto *newButton = new QPushButton(tr("New Project…"));
    connect(newButton, &QPushButton::clicked, this, [this] {
        NewProjectDialog dialog(this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        auto *window = new MainWindow;
        window->show();
        window->createProject(dialog.project());
        close();
    });
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(newButton);
    buttons->addWidget(openButton);
    layout->addLayout(buttons);
    auto *plugins = new QPushButton(tr("Plugins…"));
    connect(plugins, &QPushButton::clicked, this, [this] { PluginsDialog::manage(this); });
    auto *preferences = new QPushButton(tr("Preferences…"));
    preferences->setObjectName(QStringLiteral("preferences"));
    connect(preferences, &QPushButton::clicked, this, [this] { MainWindow::showPreferences(this); });
    connect(new QShortcut(Shortcuts::keys(QStringLiteral("edit.preferences")), this), &QShortcut::activated, preferences,
            &QPushButton::click);
    auto *more = new QHBoxLayout;
    more->addWidget(plugins);
    more->addWidget(preferences);
    layout->addLayout(more);
    layout->addSpacing(12);
    layout->addWidget(new QLabel(tr("Recent projects")));
    layout->addWidget(m_recent, 1);
}

void WelcomeWindow::fillRecent()
{
    m_recent->clear();
    const QStringList paths = Settings::recentProjects();
    for (const QString &path : paths) {
        auto *item = new QListWidgetItem(QDir(path).dirName() + u'\n' + QDir::toNativeSeparators(path));
        item->setData(Qt::UserRole, path);
        item->setToolTip(QDir::toNativeSeparators(path));
        m_recent->addItem(item);
    }
    if (paths.isEmpty()) {
        auto *item = new QListWidgetItem(tr("No recent projects"));
        item->setFlags(Qt::NoItemFlags);
        m_recent->addItem(item);
    }
}

void WelcomeWindow::open(const QString &path)
{
    if (!QFileInfo(path).isDir()) {
        QMessageBox::warning(this, tr("Folder not found"),
                             tr("%1 no longer exists.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    auto *window = new MainWindow;
    window->openProject(path);
    window->show();
    close();
}
