#include "preferencesdialog.h"

#include "languages.h"
#include "plugins.h"
#include "settings.h"
#include "tools.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFontInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

PreferencesDialog::PreferencesDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Preferences"));
    auto *tabs = new QTabWidget;
    tabs->addTab(editorPage(), tr("Editor"));
    tabs->addTab(appearancePage(), tr("Appearance"));
    tabs->addTab(languagesPage(), tr("Languages"));
    tabs->addTab(programsPage(), tr("Programs"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs);
    layout->addWidget(buttons);
    resize(720, 460);
}

void PreferencesDialog::set(const QString &key, const QJsonValue &value)
{
    Settings::setConfigValue(key, value);
    emit changed();
}

QWidget *PreferencesDialog::editorPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    const Settings::Editor current = Settings::editor();
    const auto check = [&](const QString &label, const QString &key, bool value) {
        auto *box = new QCheckBox(label);
        box->setChecked(value);
        connect(box, &QCheckBox::toggled, this, [this, key](bool on) { set(key, on); });
        form->addRow(box);
    };
    check(tr("Show line numbers"), QStringLiteral("lineNumbers"), current.lineNumbers);
    check(tr("Highlight current line"), QStringLiteral("highlightLine"), current.highlightLine);
    check(tr("Indent new lines automatically"), QStringLiteral("autoIndent"), current.autoIndent);
    check(tr("Insert spaces instead of tabs"), QStringLiteral("insertSpaces"), current.insertSpaces);
    check(tr("Save modified files every 5 seconds"), QStringLiteral("autoSave"), Settings::autoSave());

    auto *width = new QComboBox;
    for (const int n : {2, 4, 8})
        width->addItem(tr("%1 spaces").arg(n), n);
    width->setCurrentIndex(qMax(0, width->findData(current.tabWidth)));
    connect(width, &QComboBox::currentIndexChanged, this,
            [this, width] { set(QStringLiteral("tabWidth"), width->currentData().toInt()); });
    form->addRow(tr("Tab width:"), width);
    return page;
}

QWidget *PreferencesDialog::appearancePage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    auto *scheme = new QComboBox;
    scheme->addItem(tr("Follow system"), QStringLiteral("system"));
    scheme->addItem(tr("Light"), QStringLiteral("light"));
    scheme->addItem(tr("Dark"), QStringLiteral("dark"));
    scheme->setCurrentIndex(qMax(0, scheme->findData(Settings::colorScheme())));
    connect(scheme, &QComboBox::currentIndexChanged, this, [this, scheme] {
        set(QStringLiteral("colorScheme"), scheme->currentData().toString());
        Settings::applyColorScheme();
    });
    form->addRow(tr("Color scheme:"), scheme);

    const QFont font = Settings::editor().font;
    auto *family = new QFontComboBox;
    family->setFontFilters(QFontComboBox::MonospacedFonts);
    family->setCurrentFont(QFont(QFontInfo(font).family()));
    connect(family, &QFontComboBox::currentFontChanged, this,
            [this](const QFont &f) { set(QStringLiteral("fontFamily"), f.family()); });
    form->addRow(tr("Editor font:"), family);

    auto *size = new QSpinBox;
    size->setRange(6, 48);
    size->setValue(QFontInfo(font).pointSize());
    connect(size, &QSpinBox::valueChanged, this,
            [this](int value) { set(QStringLiteral("fontSize"), value); });
    form->addRow(tr("Font size:"), size);
    return page;
}

QWidget *PreferencesDialog::languagesPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *label = new QLabel(tr("The languages of your plugins use language servers for completion, errors and "
                                "navigation, which are installed separately. Double-click a command to change it."));
    label->setWordWrap(true);
    auto *list = new QTreeWidget;
    list->setHeaderLabels({tr("Language"), tr("Command"), tr("Status")});
    list->setRootIsDecorated(false);
    list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    const auto update = [](QTreeWidgetItem *item, const ServerInfo &server) {
        const QList<QStringList> found = Languages::serverCommands(server.key);
        const QString own = Languages::configuredCommand(server.key);
        item->setText(1, !own.isEmpty() ? own : found.isEmpty() ? QString() : found.first().join(u' '));
        item->setText(2, found.isEmpty() ? server.installHint : tr("Installed"));
        item->setToolTip(1, item->text(1));
        item->setToolTip(2, item->text(2));
    };
    const QList<ServerInfo> servers = Languages::servers();
    for (const ServerInfo &server : servers) {
        auto *item = new QTreeWidgetItem(list, {server.name});
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        update(item, server);
    }
    list->header()->resizeSection(0, 170);
    list->header()->resizeSection(1, 240);
    connect(list, &QTreeWidget::itemDoubleClicked, this, [list](QTreeWidgetItem *item) { list->editItem(item, 1); });
    connect(list, &QTreeWidget::itemChanged, this, [this, list, update, servers](QTreeWidgetItem *item, int column) {
        if (column != 1)
            return;
        const QSignalBlocker blocker(list);
        const ServerInfo &server = servers[list->indexOfTopLevelItem(item)];
        Languages::setConfiguredCommand(server.key, item->text(1));
        update(item, server);
        emit changed();
    });
    layout->addWidget(label);
    layout->addWidget(list);
    return page;
}

QWidget *PreferencesDialog::programsPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    auto *label = new QLabel(tr("The programs your plugins use are found automatically. Choose a folder to use another copy."));
    label->setWordWrap(true);
    form->addRow(label);
    for (const QJsonObject &setting : Tools::settings()) {
        const QString key = setting[u"key"].toString();
        const QString name = setting[u"name"].toString();
        const bool folder = setting.contains(u"folders");
        auto *edit = new QLineEdit;
        edit->setObjectName(key);
        auto *row = new QHBoxLayout;
        row->addWidget(edit, 1);
        if (!folder) {
            edit->setText(Tools::configuredSetting(key));
            edit->setPlaceholderText(tr("Automatic"));
            connect(edit, &QLineEdit::editingFinished, this, [this, setting, edit] {
                Tools::setSetting(setting, edit->text().trimmed());
                emit changed();
            });
            form->addRow(name + u':', row);
            continue;
        }
        edit->setReadOnly(true);
        edit->setPlaceholderText(tr("Not found"));
        auto *choose = new QPushButton(tr("Choose…"));
        auto *automatic = new QPushButton(tr("Automatic"));
        const auto update = [this, setting, key, edit, automatic] {
            edit->setText(QDir::toNativeSeparators(Tools::setting(setting)));
            if (edit->text().isEmpty() && setting.contains(u"unlessFound"))
                edit->setPlaceholderText(tr("The one on your PATH"));
            automatic->setEnabled(!Tools::configuredSetting(key).isEmpty());
            for (const auto &refresh : std::as_const(m_programs)) // they may be inside that folder
                refresh();
        };
        update();
        connect(choose, &QPushButton::clicked, this, [this, setting, name, update, edit] {
            const QString path = QFileDialog::getExistingDirectory(this, tr("Choose the Folder of %1").arg(name), edit->text());
            if (path.isEmpty())
                return;
            if (!Tools::setSetting(setting, path)) {
                QMessageBox::warning(this, tr("Not found"), tr("%1 does not look like this: %2")
                                                                .arg(QDir::toNativeSeparators(path), name));
                return;
            }
            update();
            emit changed();
        });
        connect(automatic, &QPushButton::clicked, this, [this, setting, update] {
            Tools::setSetting(setting, {});
            update();
            emit changed();
        });
        row->addWidget(choose);
        row->addWidget(automatic);
        form->addRow(name + u':', row);
    }
    const QStringList names = Tools::names();
    for (const QString &name : names) {
        auto *path = new QLineEdit;
        path->setObjectName(name);
        path->setReadOnly(true);
        path->setPlaceholderText(tr("Not found"));
        const auto update = [path, name] { path->setText(QDir::toNativeSeparators(Tools::find(name))); };
        update();
        m_programs << update;
        auto *choose = new QPushButton(tr("Choose…"));
        auto *automatic = new QPushButton(tr("Automatic"));
        automatic->setEnabled(!Tools::configuredPath(name).isEmpty());
        connect(choose, &QPushButton::clicked, this, [this, name, update, automatic] {
            const QString folder = QFileDialog::getExistingDirectory(this, tr("Choose the Folder of %1").arg(name));
            if (folder.isEmpty())
                return;
            if (!Tools::setConfiguredPath(name, folder)) {
                QMessageBox::warning(this, tr("Not found"), tr("There is no %1 in %2 or its bin folder.")
                                                                .arg(name, QDir::toNativeSeparators(folder)));
                return;
            }
            automatic->setEnabled(true);
            update();
            emit changed();
        });
        connect(automatic, &QPushButton::clicked, this, [this, name, update, automatic] {
            Tools::setConfiguredPath(name, {});
            automatic->setEnabled(!Tools::configuredPath(name).isEmpty());
            update();
            emit changed();
        });
        auto *row = new QHBoxLayout;
        row->addWidget(path, 1);
        row->addWidget(choose);
        row->addWidget(automatic);
        form->addRow(name + u':', row);
    }
    auto *area = new QScrollArea; // many plugins bring many programs
    area->setWidget(page);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    return area;
}
