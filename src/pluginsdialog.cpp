#include "pluginsdialog.h"

#include "icons.h"
#include "listrows.h"
#include "mainwindow.h"
#include "plugins.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum Role { CategoryRole = Qt::UserRole, InstalledRole };

// The choices at the left that are no categories.
const QString kAll = QStringLiteral("*"), kInstalled = QStringLiteral("+");

} // namespace

PluginsDialog::PluginsDialog(QWidget *parent)
    : QDialog(parent), m_filter(new QLineEdit), m_categories(ListRows::sideList()), m_list(new QTreeWidget),
      m_nothing(new QLabel(tr("No plugins found.")))
{
    setWindowTitle(tr("Plugins"));
    const auto choice = [this](const QIcon &icon, const QString &name, const QString &id) {
        auto *item = new QListWidgetItem(icon, name, m_categories);
        item->setData(CategoryRole, id);
    };
    choice(Icons::get(Icons::Plugins), tr("All"), kAll);
    choice(Icons::get(Icons::Check), tr("Installed"), kInstalled);
    QStringList categories = {QStringLiteral("Frameworks"), QStringLiteral("Languages")};
    for (const Plugin &plugin : Plugins::all())
        if (!categories.contains(plugin.category))
            categories << plugin.category;
    for (const QString &category : std::as_const(categories))
        choice(ListRows::categoryIcon(category), category, category);
    m_categories->setCurrentRow(0);
    connect(m_categories, &QListWidget::currentRowChanged, this, [this] {
        applyFilter();
        m_list->scrollToTop();
    });

    auto *label = new QLabel(tr("Plugins teach Fide about languages, frameworks and tools. The programs they use, "
                                "such as the Flutter SDK or Node.js, are not part of them."));
    label->setWordWrap(true);
    m_filter->setPlaceholderText(tr("Search plugins…"));
    m_filter->setClearButtonEnabled(true);
    connect(m_filter, &QLineEdit::textChanged, this, &PluginsDialog::applyFilter);
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setHeaderHidden(true);
    m_list->setColumnCount(2);
    m_list->setRootIsDecorated(false);
    m_list->setIndentation(0);
    m_list->setItemsExpandable(false);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_nothing->setAlignment(Qt::AlignCenter);
    m_nothing->setForegroundRole(QPalette::PlaceholderText);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *addButton = new QPushButton(Icons::get(Icons::Add), tr("Add from File…"));
    addButton->setAutoDefault(false); // Return belongs to the search
    connect(addButton, &QPushButton::clicked, this, &PluginsDialog::addFile);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(addButton);
    bottom->addWidget(buttons, 1);

    auto *right = new QVBoxLayout;
    right->setContentsMargins(20, 16, 20, 16);
    right->setSpacing(10);
    right->addWidget(label);
    right->addWidget(m_filter);
    right->addWidget(m_list, 1);
    right->addWidget(m_nothing, 1);
    right->addLayout(bottom);
    auto *side = new QVBoxLayout;
    side->setContentsMargins(8, 12, 8, 12);
    side->addWidget(m_categories);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(side);
    layout->addWidget(ListRows::sideLine());
    layout->addLayout(right, 1);
    resize(860, 600);
    fill();
    m_filter->setFocus();
}

bool PluginsDialog::manage(QWidget *parent)
{
    const auto snapshot = [] {
        QList<QJsonObject> out;
        for (const Plugin &plugin : Plugins::installed())
            out << plugin.data;
        return out;
    };
    const auto before = snapshot();
    PluginsDialog dialog(parent);
    dialog.exec();
    if (snapshot() == before)
        return false;
    MainWindow::pluginsChanged();
    return true;
}

void PluginsDialog::fill()
{
    const int scroll = m_list->verticalScrollBar()->value();
    m_list->clear();
    QStringList categories = {tr("Installed"), QStringLiteral("Frameworks"), QStringLiteral("Languages")};
    for (const Plugin &plugin : Plugins::all())
        if (!categories.contains(plugin.category))
            categories << plugin.category;
    for (const QString &category : std::as_const(categories)) {
        auto *heading = new QTreeWidgetItem(m_list, {category});
        for (const Plugin &plugin : Plugins::all()) {
            const bool installed = Plugins::isInstalled(plugin.id);
            if (installed ? category != categories.first() : category != plugin.category)
                continue;
            QString description = plugin.description;
            if (!plugin.official)
                description += tr(" (added by you)");
            auto *item = new QTreeWidgetItem(heading, {plugin.name});
            item->setIcon(0, ListRows::categoryIcon(plugin.category));
            item->setData(0, RowDelegate::DetailRole, description);
            item->setData(0, Qt::AccessibleDescriptionRole, description);
            item->setData(0, CategoryRole, plugin.category);
            item->setData(0, InstalledRole, installed);
            item->setToolTip(0, description);
            auto *button = new QPushButton(installed ? tr("Remove") : tr("Install"));
            button->setObjectName(plugin.id);
            button->setAutoDefault(false);
            // Later: the list, with this button, is built again.
            connect(button, &QPushButton::clicked, this, [this, id = plugin.id] { toggle(id); }, Qt::QueuedConnection);
            auto *cell = new QWidget; // or the button would be as high as the row
            auto *cellLayout = new QHBoxLayout(cell);
            cellLayout->setContentsMargins(0, 0, 8, 0);
            cellLayout->addWidget(button);
            m_list->setItemWidget(item, 1, cell);
        }
        heading->setExpanded(true);
    }
    applyFilter();
    m_list->verticalScrollBar()->setValue(scroll);
}

void PluginsDialog::applyFilter()
{
    const QString text = m_filter->text().trimmed();
    const QString category = m_categories->currentItem()->data(CategoryRole).toString();
    bool found = false;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *heading = m_list->topLevelItem(i);
        bool any = false;
        for (int j = 0; j < heading->childCount(); ++j) {
            QTreeWidgetItem *item = heading->child(j);
            const bool chosen = category == kAll || (category == kInstalled ? item->data(0, InstalledRole).toBool() : item->data(0, CategoryRole) == category);
            const bool match = chosen
                && (item->text(0).contains(text, Qt::CaseInsensitive)
                    || item->data(0, RowDelegate::DetailRole).toString().contains(text, Qt::CaseInsensitive));
            item->setHidden(!match);
            any = any || match;
        }
        heading->setHidden(!any);
        found = found || any;
    }
    m_list->setVisible(found);
    m_nothing->setVisible(!found);
}

void PluginsDialog::toggle(const QString &id)
{
    if (!Plugins::isInstalled(id)) {
        Plugins::install({id});
        const QList<Plugin> companions = Plugins::companions(id);
        for (const Plugin &plugin : companions)
            if (QMessageBox::question(this, tr("Install Plugin"),
                                      tr("The plugin %1 goes well with this one.\n\n%2.\n\nInstall it too?")
                                          .arg(plugin.name, plugin.description))
                == QMessageBox::Yes)
                Plugins::install({plugin.id});
    } else {
        QStringList names;
        for (const Plugin &plugin : Plugins::dependents(id))
            names << plugin.name;
        if (!names.isEmpty()
            && QMessageBox::question(this, tr("Remove Plugin"),
                                     tr("These plugins need it and will be removed too: %1.").arg(names.join(QStringLiteral(", "))),
                                     QMessageBox::Ok | QMessageBox::Cancel)
                != QMessageBox::Ok)
            return;
        Plugins::remove(id);
    }
    fill();
}

void PluginsDialog::addFile()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Add Plugin"), {}, tr("Fide plugins (*.json)"));
    if (path.isEmpty())
        return;
    if (QMessageBox::question(this, tr("Add Plugin"),
                              tr("Only add plugins from people you trust: a plugin chooses which programs Fide runs.\n\nAdd %1?")
                                  .arg(QFileInfo(path).fileName()),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    if (const QString error = Plugins::addFile(path); !error.isEmpty())
        QMessageBox::warning(this, tr("Add Plugin"), error);
    fill();
}
