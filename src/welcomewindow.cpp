#include "welcomewindow.h"

#include "flatstyle.h"
#include "icons.h"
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
#include <QPainter>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

// The name of a project, and below it in gray where it is.
class ProjectDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {100, 2 * option.fontMetrics.height() + 16};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        const QString all = index.data().toString(); // the option has other line breaks
        const QString name = all.section(u'\n', 0, 0), path = all.section(u'\n', 1);
        const QIcon icon = item.icon;
        item.text.clear();
        item.icon = {};
        item.features = QStyleOptionViewItem::None;
        item.showDecorationSelected = true; // the whole row
        if (item.state & QStyle::State_Selected)
            item.state &= ~QStyle::State_HasFocus; // no frame on top of that
        item.widget->style()->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);

        const QPalette::ColorGroup group = item.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive;
        // Fide's own style only tints what is selected, so the text stays as it is.
        const bool selected = item.state & QStyle::State_Selected && !qobject_cast<const FlatStyle *>(item.widget->style());
        const QColor color = item.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text);
        QColor muted = color;
        muted.setAlphaF(0.65f);
        const int line = item.fontMetrics.height();
        const QRect area = item.rect.adjusted(12, 8, -12, -8);
        painter->save();
        QPixmap folder = icon.pixmap({16, 16}, painter->device()->devicePixelRatio());
        if (selected) { // gray is hard to see on that
            QPainter tint(&folder);
            tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
            tint.fillRect(folder.rect(), color);
        }
        painter->drawPixmap(QStyle::alignedRect(item.direction, Qt::AlignLeft | Qt::AlignVCenter, {16, 16}, area), folder);
        const QRect text = QStyle::visualRect(item.direction, area, area.adjusted(28, 0, 0, 0));
        const int flags = int(QStyle::visualAlignment(item.direction, Qt::AlignLeft | Qt::AlignVCenter)) | Qt::TextSingleLine;
        painter->setFont(item.font);
        painter->setPen(color);
        painter->drawText(QRect(text.left(), text.top(), text.width(), line), flags, item.fontMetrics.elidedText(name, Qt::ElideRight, text.width()));
        painter->setPen(muted);
        painter->drawText(QRect(text.left(), text.top() + line, text.width(), line), flags, item.fontMetrics.elidedText(path, Qt::ElideMiddle, text.width()));
        painter->restore();
    }
};

// Styles disagree on where the text of a wide button goes; Breeze centers it. Here it is
// always below the heading.
class ActionButton : public QToolButton
{
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStylePainter painter(this);
        QStyleOptionToolButton option;
        initStyleOption(&option);
        option.text.clear();
        option.icon = {};
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        const QRect area = rect().adjusted(4, 0, -4, 0);
        icon().paint(&painter, QStyle::alignedRect(layoutDirection(), Qt::AlignLeft | Qt::AlignVCenter, iconSize(), area));
        const QRect label = QStyle::visualRect(layoutDirection(), area, area.adjusted(iconSize().width() + 8, 0, 0, 0));
        painter.drawItemText(label, int(QStyle::visualAlignment(layoutDirection(), Qt::AlignLeft | Qt::AlignVCenter)), palette(),
                             isEnabled(), text(), QPalette::WindowText);
    }
};

QLabel *heading(const QString &text)
{
    auto *label = new QLabel(text);
    QFont bold = label->font();
    bold.setBold(true);
    label->setFont(bold);
    return label;
}

} // namespace

WelcomeWindow::WelcomeWindow(QWidget *parent) : QWidget(parent), m_recent(new QListWidget), m_noRecent(new QLabel)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Fide"));
    resize(800, 500);

    // What to do is at the left, the projects are at the right.
    auto *actions = new QVBoxLayout;
    actions->setContentsMargins(20, 24, 20, 20);
    actions->setSpacing(2);
    const auto button = [actions](Icons::Shape icon, const QString &text) {
        auto *out = new ActionButton;
        out->setIcon(Icons::get(icon));
        out->setIconSize({16, 16});
        out->setText(text);
        out->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        out->setAutoRaise(true);
        out->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        out->setMinimumHeight(34);
        actions->addWidget(out);
        return out;
    };

    auto *icon = new QLabel;
    icon->setPixmap(QIcon(QStringLiteral(":/fide.svg")).pixmap(QSize(56, 56), devicePixelRatio()));
    auto *title = new QLabel(QStringLiteral("Fide"));
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 1.8);
    big.setBold(true);
    title->setFont(big);
    auto *version = new QLabel(tr("Version %1").arg(QApplication::applicationVersion()));
    version->setForegroundRole(QPalette::PlaceholderText);
    auto *names = new QVBoxLayout;
    names->setSpacing(0);
    names->addWidget(title);
    names->addWidget(version);
    auto *header = new QHBoxLayout;
    header->setSpacing(12);
    header->addWidget(icon);
    header->addLayout(names, 1);
    header->setAlignment(names, Qt::AlignVCenter);
    actions->addLayout(header);
    auto *subtitle = new QLabel(tr("A simple editor that plugins turn into your IDE"));
    subtitle->setWordWrap(true);
    actions->addSpacing(10);
    actions->addWidget(subtitle);

    actions->addSpacing(20);
    actions->addWidget(heading(tr("Start")));
    actions->addSpacing(4);
    auto *newButton = button(Icons::NewFolder, tr("New Project…"));
    connect(newButton, &QToolButton::clicked, this, [this] {
        NewProjectDialog dialog(this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        auto *window = new MainWindow;
        window->show();
        window->createProject(dialog.project());
        close();
    });
    auto *openButton = button(Icons::Files, tr("Open Folder…"));
    connect(openButton, &QToolButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Open Project"));
        if (!path.isEmpty())
            open(path);
    });

    actions->addSpacing(16);
    actions->addWidget(heading(tr("Set Up")));
    actions->addSpacing(4);
    auto *plugins = button(Icons::Plugins, tr("Plugins…"));
    connect(plugins, &QToolButton::clicked, this, [this] { PluginsDialog::manage(this); });
    auto *preferences = button(Icons::Sliders, tr("Preferences…"));
    preferences->setObjectName(QStringLiteral("preferences"));
    connect(preferences, &QToolButton::clicked, this, [this] { MainWindow::showPreferences(this); });
    actions->addStretch(1);

    connect(new QShortcut(Shortcuts::keys(QStringLiteral("edit.preferences")), this), &QShortcut::activated, preferences,
            &QToolButton::click);
    connect(new QShortcut(Shortcuts::keys(QStringLiteral("file.open")), this), &QShortcut::activated, openButton, &QToolButton::click);
    connect(new QShortcut(Shortcuts::keys(QStringLiteral("file.quit")), this), &QShortcut::activated, qApp,
            &QApplication::quit);

    m_recent->setContextMenuPolicy(Qt::CustomContextMenu);
    m_recent->setItemDelegate(new ProjectDelegate(m_recent));
    m_recent->setFrameShape(QFrame::NoFrame);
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

    m_noRecent->setText(tr("No recent projects.\nThe folders you open are listed here."));
    m_noRecent->setAlignment(Qt::AlignCenter);
    m_noRecent->setForegroundRole(QPalette::PlaceholderText);
    auto *projects = new QWidget;
    projects->setAutoFillBackground(true);
    projects->setBackgroundRole(QPalette::Base);
    auto *column = new QVBoxLayout(projects);
    column->setContentsMargins(12, 24, 12, 12);
    column->setSpacing(10);
    QLabel *recent = heading(tr("Recent Projects"));
    recent->setIndent(12); // above the icons
    column->addWidget(recent);
    column->addWidget(m_recent, 1);
    column->addWidget(m_noRecent, 1);

    auto *side = new QWidget;
    side->setLayout(actions);
    side->setFixedWidth(260);
    auto *line = new QFrame;
    line->setFrameShape(QFrame::VLine);
    line->setFrameShadow(QFrame::Plain);
    line->setForegroundRole(QPalette::Mid);
    line->setFixedWidth(1);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(side);
    layout->addWidget(line);
    layout->addWidget(projects, 1);
    if (m_recent->count())
        m_recent->setFocus(); // Return opens the last one
}

void WelcomeWindow::fillRecent()
{
    m_recent->clear();
    const QStringList paths = Settings::recentProjects();
    for (const QString &path : paths) {
        auto *item = new QListWidgetItem(Icons::get(Icons::Files), QDir(path).dirName() + u'\n' + QDir::toNativeSeparators(path));
        item->setData(Qt::UserRole, path);
        item->setToolTip(QDir::toNativeSeparators(path));
        m_recent->addItem(item);
    }
    m_recent->setCurrentRow(0);
    m_recent->setVisible(!paths.isEmpty());
    m_noRecent->setVisible(paths.isEmpty());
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
