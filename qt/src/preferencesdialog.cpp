#include "preferencesdialog.h"

#include "fluttersdk.h"
#include "languages.h"
#include "settings.h"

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
    tabs->addTab(flutterPage(), tr("Flutter SDK"));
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
    auto *label = new QLabel(tr("Fide uses language servers for completion, errors and navigation. Install the ones you "
                                "need; double-click a command to use a different one."));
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
    for (const ServerInfo &server : Languages::servers()) {
        auto *item = new QTreeWidgetItem(list, {server.name});
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        update(item, server);
    }
    list->header()->resizeSection(0, 170);
    list->header()->resizeSection(1, 240);
    connect(list, &QTreeWidget::itemDoubleClicked, this, [list](QTreeWidgetItem *item) { list->editItem(item, 1); });
    connect(list, &QTreeWidget::itemChanged, this, [this, list, update](QTreeWidgetItem *item, int column) {
        if (column != 1)
            return;
        const QSignalBlocker blocker(list);
        const ServerInfo &server = Languages::servers()[list->indexOfTopLevelItem(item)];
        Languages::setConfiguredCommand(server.key, item->text(1));
        update(item, server);
        emit changed();
    });
    layout->addWidget(label);
    layout->addWidget(list);
    return page;
}

QWidget *PreferencesDialog::flutterPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *label = new QLabel;
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    const auto update = [label] {
        const auto show = [](const QString &path) {
            return path.isEmpty() ? tr("not found") : QDir::toNativeSeparators(path);
        };
        label->setText(tr("Flutter: %1\n\nDart: %2")
                           .arg(show(FlutterSdk::findFlutter()), show(FlutterSdk::findDart())));
    };
    update();
    auto *browse = new QPushButton(tr("Choose SDK Folder…"));
    connect(browse, &QPushButton::clicked, this, [this, update] {
        const QString sdk = QFileDialog::getExistingDirectory(this, tr("Choose Flutter SDK Folder"));
        if (sdk.isEmpty())
            return;
        const QString flutter = FlutterSdk::flutterInSdk(sdk);
        if (flutter.isEmpty()) {
            QMessageBox::warning(this, tr("Not a Flutter SDK"),
                                 tr("There is no flutter tool in the bin folder of %1.")
                                     .arg(QDir::toNativeSeparators(sdk)));
            return;
        }
        FlutterSdk::saveConfigured(flutter);
        update();
        emit changed();
    });
    layout->addWidget(label);
    layout->addWidget(browse, 0, Qt::AlignLeft);

    auto *chrome = new QLineEdit(Settings::config()[u"chromePath"].toString());
    chrome->setPlaceholderText(tr("Found automatically"));
    connect(chrome, &QLineEdit::editingFinished, this,
            [this, chrome] { set(QStringLiteral("chromePath"), chrome->text().trimmed()); });
    layout->addSpacing(12);
    layout->addWidget(new QLabel(tr("Chrome program for web apps:")));
    layout->addWidget(chrome);
    layout->addStretch();
    return page;
}
