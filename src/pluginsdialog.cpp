#include "pluginsdialog.h"

#include "mainwindow.h"
#include "plugins.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QTreeWidget>
#include <QVBoxLayout>

PluginsDialog::PluginsDialog(QWidget *parent)
    : QDialog(parent), m_filter(new QLineEdit), m_list(new QTreeWidget)
{
    setWindowTitle(tr("Plugins"));
    auto *label = new QLabel(tr("Plugins teach Fide about languages, frameworks and tools. The programs they use, "
                                "such as the Flutter SDK or Node.js, are not part of them."));
    label->setWordWrap(true);
    m_filter->setPlaceholderText(tr("Search plugins…"));
    m_filter->setClearButtonEnabled(true);
    connect(m_filter, &QLineEdit::textChanged, this, &PluginsDialog::applyFilter);
    m_list->setHeaderHidden(true);
    m_list->setColumnCount(3);
    m_list->setRootIsDecorated(false);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->addButton(tr("Add from File…"), QDialogButtonBox::ActionRole), &QPushButton::clicked, this,
            &PluginsDialog::addFile);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);
    layout->addWidget(buttons);
    resize(760, 600);
    fill();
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
        QFont bold = m_list->font();
        bold.setBold(true);
        heading->setFont(0, bold);
        for (const Plugin &plugin : Plugins::all()) {
            const bool installed = Plugins::isInstalled(plugin.id);
            if (installed ? category != categories.first() : category != plugin.category)
                continue;
            QString description = plugin.description;
            if (!plugin.official)
                description += tr(" (added by you)");
            auto *item = new QTreeWidgetItem(heading, {plugin.name, description});
            item->setToolTip(1, description);
            auto *button = new QPushButton(installed ? tr("Remove") : tr("Install"));
            button->setObjectName(plugin.id);
            // Later: the list, with this button, is built again.
            connect(button, &QPushButton::clicked, this, [this, id = plugin.id] { toggle(id); }, Qt::QueuedConnection);
            m_list->setItemWidget(item, 2, button);
        }
        heading->setExpanded(true);
    }
    applyFilter();
    m_list->verticalScrollBar()->setValue(scroll);
}

void PluginsDialog::applyFilter()
{
    const QString text = m_filter->text().trimmed();
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *heading = m_list->topLevelItem(i);
        bool any = false;
        for (int j = 0; j < heading->childCount(); ++j) {
            QTreeWidgetItem *item = heading->child(j);
            const bool match = item->text(0).contains(text, Qt::CaseInsensitive) || item->text(1).contains(text, Qt::CaseInsensitive);
            item->setHidden(!match);
            any = any || match;
        }
        heading->setHidden(!any);
    }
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
