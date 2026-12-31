#include "preferencesdialog.h"

#include "languages.h"
#include "managedservers.h"
#include "plugins.h"
#include "processrunner.h"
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
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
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

PreferencesDialog::~PreferencesDialog()
{
    endProcesses(this);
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

    auto *format = new QCheckBox(tr("Format a file when you save it, if its language server can"));
    format->setObjectName(QStringLiteral("formatOnSave"));
    format->setChecked(Settings::formatOnSave());
    connect(format, &QCheckBox::toggled, this, [](bool on) { Settings::setFormatOnSave(on); });
    form->addRow(format);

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

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    if (Settings::hasSystemStyle()) {
        auto *style = new QComboBox;
        style->setObjectName(QStringLiteral("style"));
        style->addItem(tr("Follow system"), false);
        style->addItem(QStringLiteral("Fide"), true);
        style->setCurrentIndex(style->findData(Settings::ownStyle()));
        connect(style, &QComboBox::currentIndexChanged, this, [style] {
            Settings::setOwnStyle(style->currentData().toBool());
            Settings::applyColorScheme();
        });
        form->addRow(tr("Style:"), style);
    }
#endif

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
                                "navigation. Fide can install most of them for you, or uses the ones you have. "
                                "Double-click a command to change it."));
    label->setWordWrap(true);
    auto *list = new QTreeWidget;
    list->setObjectName(QStringLiteral("languages"));
    list->setHeaderLabels({tr("Language"), tr("Command"), tr("Status"), {}});
    list->setRootIsDecorated(false);
    list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    const QList<ServerInfo> servers = Languages::servers();
    ManagedServers *managed = ManagedServers::instance();
    // Programs that were found but are not language servers, see ServerInfo::checks.
    const auto broken = std::make_shared<QSet<QString>>();
    const auto update = [list, servers, managed, broken] {
        const QSignalBlocker blocker(list);
        for (int i = 0; i < servers.size(); ++i) {
            const ServerInfo &server = servers[i];
            QTreeWidgetItem *item = list->topLevelItem(i);
            auto *button = list->itemWidget(item, 3)->findChild<QPushButton *>();
            const QString own = Languages::configuredCommand(server.key);
            QList<QStringList> found = Languages::serverCommands(server.key);
            if (own.isEmpty())
                found.removeIf([&](const QStringList &command) { return broken->contains(command.first()); });
            const bool installing = managed->isInstalling(server);
            const bool installed = ManagedServers::isInstalled(server);
            const bool available = ManagedServers::available(server);

            QString command = own;
            if (own.isEmpty() && !found.isEmpty()) {
                QStringList words = found.first();
                for (QString &word : words) // as it has to be written to be read again
                    if (word.contains(u' '))
                        word = u'"' + word + u'"';
                command = words.join(u' ');
            }
            item->setText(1, command);
            item->setToolTip(1, command);
            if (installing)
                item->setText(2, managed->progress(server));
            else if (!found.isEmpty())
                item->setText(2, installed && found.first().first().startsWith(ManagedServers::folder(server) + u'/')
                                     ? tr("Installed by Fide") : tr("Installed"));
            else if (!own.isEmpty())
                item->setText(2, tr("The command was not found"));
            else
                item->setText(2, available ? tr("Not installed") : server.installHint);
            item->setToolTip(2, found.isEmpty() && !installing ? server.installHint : item->text(2));

            // Installing would not help if the user set another command.
            button->setVisible(installing || installed || (available && found.isEmpty() && own.isEmpty()));
            button->setText(installing ? tr("Cancel") : installed ? tr("Remove") : tr("Install"));
            button->setToolTip(installing || installed ? QString() : tr("Runs or downloads:\n%1").arg(ManagedServers::source(server)));
        }
    };
    for (const ServerInfo &server : servers) {
        auto *item = new QTreeWidgetItem(list, {server.name});
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        auto *button = new QPushButton;
        button->setObjectName(server.key);
        button->setAutoDefault(false);
        auto *cell = new QWidget; // the list shows its widgets again after they were hidden
        auto *cellLayout = new QHBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->addWidget(button);
        list->setItemWidget(item, 3, cell);
        connect(button, &QPushButton::clicked, this, [this, server, managed, update] {
            if (managed->isInstalling(server)) {
                managed->cancel(server);
            } else if (!ManagedServers::isInstalled(server)) {
                managed->install(server);
            } else {
                // One folder may hold the servers of several languages.
                QStringList names;
                for (const ServerInfo &other : Languages::servers())
                    if (ManagedServers::folder(other) == ManagedServers::folder(server))
                        names << other.name;
                if (QMessageBox::question(this, tr("Remove Language Server"),
                                          tr("Remove the language server Fide installed for %1?").arg(names.join(QStringLiteral(", "))))
                    != QMessageBox::Yes)
                    return;
                if (const QString error = managed->remove(server); !error.isEmpty())
                    QMessageBox::warning(this, tr("Remove Language Server"), error);
            }
            update();
        });

        for (const QStringList &command : server.commands) {
            const QJsonValue expected = server.checks[command.value(0)];
            const QString path = expected.isString() ? Tools::find(command.value(0)) : QString();
            if (path.isEmpty())
                continue;
            auto *process = new QProcess(this);
            process->setProcessChannelMode(QProcess::MergedChannels);
            process->setProcessEnvironment(Tools::environment());
            process->setWorkingDirectory(QDir::tempPath());
            const auto failed = [broken, path, update] {
                broken->insert(path);
                update();
            };
            connect(process, &QProcess::errorOccurred, this, [failed](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart)
                    failed();
            });
            connect(process, &QProcess::finished, this, [process, failed, expected](int code) {
                const QRegularExpression pattern(expected.toString());
                if (code != 0 || !pattern.match(QString::fromUtf8(process->readAll())).hasMatch())
                    failed();
            });
            // Once the page is there, as a failure updates it.
            QTimer::singleShot(0, process, [process, path] { process->start(path, {QStringLiteral("--version")}); });
        }
    }
    update();
    connect(managed, &ManagedServers::progressChanged, this, update);
    connect(managed, &ManagedServers::finished, this, [this, update](const ServerInfo &server, const QString &error) {
        update();
        if (!error.isEmpty())
            QMessageBox::warning(this, tr("Install Language Server"),
                                 tr("The language server for %1 could not be installed.").arg(server.name) + QStringLiteral("\n\n") + error);
    });

    list->header()->setStretchLastSection(false);
    list->header()->resizeSection(0, 180);
    list->header()->resizeSection(1, 190);
    list->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(3, QHeaderView::Fixed);
    list->header()->resizeSection(3, 100);
    connect(list, &QTreeWidget::itemDoubleClicked, this, [list](QTreeWidgetItem *item) { list->editItem(item, 1); });
    connect(list, &QTreeWidget::itemChanged, this, [this, list, update, servers](QTreeWidgetItem *item, int column) {
        if (column != 1)
            return;
        Languages::setConfiguredCommand(servers[list->indexOfTopLevelItem(item)].key, item->text(1));
        update();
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
