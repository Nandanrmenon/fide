#include "preferencesdialog.h"

#include "icons.h"
#include "languages.h"
#include "listrows.h"
#include "managedservers.h"
#include "plugins.h"
#include "processrunner.h"
#include "settings.h"
#include "shortcuts.h"
#include "snippets.h"
#include "tools.h"
#include "updates.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFontInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

PreferencesDialog::PreferencesDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Preferences"));
    auto *list = ListRows::sideList();
    list->setObjectName(QStringLiteral("pages"));
    auto *pages = new QStackedWidget;
    const auto add = [&](Icons::Shape icon, const QString &name, QWidget *page) {
        new QListWidgetItem(Icons::get(icon), name, list);
        if (page->layout())
            page->layout()->setContentsMargins(0, 0, 0, 0);
        pages->addWidget(page);
    };
    add(Icons::Pencil, tr("Editor"), editorPage());
    add(Icons::Contrast, tr("Appearance"), appearancePage());
    add(Icons::Keyboard, tr("Shortcuts"), shortcutsPage());
    add(Icons::Braces, tr("Snippets"), snippetsPage());
    add(Icons::Code, tr("Languages"), languagesPage());
    add(Icons::Terminal, tr("Programs"), programsPage());
    QLabel *title = ListRows::heading({}, 1.4);
    connect(list, &QListWidget::currentRowChanged, this, [=](int row) {
        pages->setCurrentIndex(row);
        title->setText(list->item(row)->text());
    });
    list->setCurrentRow(0);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *right = new QVBoxLayout;
    right->setContentsMargins(20, 16, 20, 16);
    right->setSpacing(12);
    right->addWidget(title);
    right->addWidget(pages, 1);
    right->addWidget(buttons);
    auto *side = new QVBoxLayout;
    side->setContentsMargins(8, 12, 8, 12);
    side->addWidget(list);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(side);
    layout->addWidget(ListRows::sideLine());
    layout->addLayout(right, 1);
    resize(900, 580);
    list->setFocus();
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
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    const Settings::Editor current = Settings::editor();
    const auto group = [form](const QString &name) {
        if (form->rowCount())
            form->addItem(new QSpacerItem(0, 8));
        form->addRow(ListRows::heading(name));
    };
    const auto check = [&](const QString &label, const QString &name, bool value, auto save) {
        auto *box = new QCheckBox(label);
        box->setObjectName(name);
        box->setChecked(value);
        connect(box, &QCheckBox::toggled, this, save);
        form->addRow(box);
        return box;
    };
    // Those of the former GTK version, which are in the other file.
    const auto config = [&](const QString &label, const QString &key, bool value) {
        check(label, key, value, [this, key](bool on) { set(key, on); });
    };
    const auto setting = [&](const QString &label, const QString &name, bool value, void (*save)(bool)) {
        check(label, name, value, [this, save](bool on) {
            save(on);
            emit changed();
        });
    };

    group(tr("Display"));
    config(tr("Show line numbers"), QStringLiteral("lineNumbers"), current.lineNumbers);
    config(tr("Highlight current line"), QStringLiteral("highlightLine"), current.highlightLine);
    setting(tr("Mark where else the name at the cursor is used"), QStringLiteral("sameNames"), current.sameNames, &Settings::setSameNames);
    setting(tr("Show types and parameter names in the code, if the language server knows them"), QStringLiteral("hints"),
            current.hints, &Settings::setHints);

    group(tr("Typing"));
    config(tr("Indent new lines automatically"), QStringLiteral("autoIndent"), current.autoIndent);
    setting(tr("Close brackets and quotes as you type"), QStringLiteral("autoClose"), current.autoClose, &Settings::setAutoClose);
    config(tr("Insert spaces instead of tabs"), QStringLiteral("insertSpaces"), current.insertSpaces);
    auto *width = new QComboBox;
    for (const int n : {2, 4, 8})
        width->addItem(tr("%1 spaces").arg(n), n);
    width->setCurrentIndex(qMax(0, width->findData(current.tabWidth)));
    connect(width, &QComboBox::currentIndexChanged, this,
            [this, width] { set(QStringLiteral("tabWidth"), width->currentData().toInt()); });
    form->addRow(tr("Tab width:"), width);

    group(tr("Saving"));
    config(tr("Save modified files every 5 seconds"), QStringLiteral("autoSave"), Settings::autoSave());
    check(tr("Format a file when you save it, if its language server can"), QStringLiteral("formatOnSave"), Settings::formatOnSave(),
          [](bool on) { Settings::setFormatOnSave(on); });

    group(tr("Updates"));
    check(tr("Look for a new version of Fide once a day"), QStringLiteral("updates"), Updates::isEnabled(), [](bool on) { Updates::setEnabled(on); })
        ->setToolTip(tr("Asks fide.blatfiron.com, where Fide is published. Nothing about you or your projects is sent."));
    return page;
}

QWidget *PreferencesDialog::appearancePage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);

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

#ifndef Q_OS_MACOS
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

    const QFont font = Settings::editorFont();
    auto *family = new QFontComboBox;
    family->setFontFilters(QFontComboBox::MonospacedFonts);
    family->setCurrentFont(QFont(QFontInfo(font).family()));
    connect(family, &QFontComboBox::currentFontChanged, this,
            [this](const QFont &f) { set(QStringLiteral("fontFamily"), f.family()); });
    form->addRow(tr("Editor font:"), family);

    auto *size = new QSpinBox;
    size->setRange(6, 48);
    size->setValue(Settings::pointSize(font));
    connect(size, &QSpinBox::valueChanged, this,
            [this](int value) { set(QStringLiteral("fontSize"), value); });
    form->addRow(tr("Font size:"), size);
    return page;
}

QWidget *PreferencesDialog::shortcutsPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *filter = new QLineEdit;
    filter->setPlaceholderText(tr("Search for a command or keys"));
    filter->setClearButtonEnabled(true);
    auto *list = new QTreeWidget;
    list->setObjectName(QStringLiteral("shortcuts"));
    list->setHeaderLabels({tr("Command"), tr("Keys")});
    list->setUniformRowHeights(true);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    auto *keys = new QKeySequenceEdit;
    keys->setObjectName(QStringLiteral("shortcutKeys"));
    keys->setMaximumSequenceLength(1);
    auto *remove = new QPushButton(tr("Remove"));
    remove->setObjectName(QStringLiteral("shortcutRemove"));
    auto *reset = new QPushButton(tr("Reset"));
    reset->setObjectName(QStringLiteral("shortcutReset"));
    auto *resetAll = new QPushButton(tr("Reset All"));
    resetAll->setObjectName(QStringLiteral("shortcutResetAll"));
    auto *note = new QLabel;
    note->setObjectName(QStringLiteral("shortcutNote"));
    note->setWordWrap(true);
    auto *take = new QPushButton(tr("Use Them Here"));
    take->setObjectName(QStringLiteral("shortcutTake"));

    QString group;
    QTreeWidgetItem *parent = nullptr;
    for (const Shortcuts::Command &command : Shortcuts::commands()) {
        if (command.group != group) {
            group = command.group;
            parent = new QTreeWidgetItem(list, {group});
            parent->setFlags(Qt::ItemIsEnabled);
            parent->setFirstColumnSpanned(true);
            parent->setExpanded(true);
        }
        auto *item = new QTreeWidgetItem(parent, {command.name});
        item->setData(0, Qt::UserRole, command.id);
    }
    const auto chosen = [list] {
        return list->currentItem() ? list->currentItem()->data(0, Qt::UserRole).toString() : QString();
    };
    const auto update = [=] {
        for (QTreeWidgetItemIterator it(list); *it; ++it) {
            const QString id = (*it)->data(0, Qt::UserRole).toString();
            if (id.isEmpty())
                continue;
            (*it)->setText(1, Shortcuts::keys(id).toString(QKeySequence::NativeText));
            QFont font = list->font();
            font.setBold(Shortcuts::isChanged(id)); // those the user changed stand out
            (*it)->setFont(1, font);
        }
        const QString id = chosen();
        const QSignalBlocker blocker(keys);
        keys->setKeySequence(id.isEmpty() ? QKeySequence() : Shortcuts::keys(id));
        keys->setEnabled(!id.isEmpty());
        remove->setEnabled(!id.isEmpty() && !Shortcuts::keys(id).isEmpty());
        reset->setEnabled(!id.isEmpty() && Shortcuts::isChanged(id));
        take->hide();
        note->setText(id.isEmpty() ? tr("Choose a command to change its keys.") : tr("Click the field and press the new keys."));
    };
    connect(list, &QTreeWidget::currentItemChanged, page, update);
    connect(list, &QTreeWidget::itemActivated, keys, [keys] { keys->setFocus(); });
    connect(filter, &QLineEdit::textChanged, list, [list](const QString &text) {
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *parent = list->topLevelItem(i);
            bool any = false;
            for (int j = 0; j < parent->childCount(); ++j) {
                QTreeWidgetItem *item = parent->child(j);
                const bool found = item->text(0).contains(text, Qt::CaseInsensitive) || item->text(1).contains(text, Qt::CaseInsensitive);
                item->setHidden(!found);
                any = any || found;
            }
            parent->setHidden(!any);
        }
    });
    connect(keys, &QKeySequenceEdit::keySequenceChanged, page, [=, this](const QKeySequence &pressed) {
        const QString id = chosen();
        take->hide();
        if (id.isEmpty() || pressed.isEmpty())
            return;
        const QString text = pressed.toString(QKeySequence::NativeText);
        if (!Shortcuts::isUsable(pressed)) {
            note->setText(tr("%1 is needed for typing. Add Ctrl or Alt, or use a function key.").arg(text));
        } else if (const QString other = Shortcuts::conflict(id, pressed); !other.isEmpty()) {
            note->setText(tr("%1 already belongs to \"%2\".").arg(text, Shortcuts::command(other).name));
            take->show();
        } else {
            Shortcuts::setKeys(id, pressed);
            update();
            note->setText(tr("%1 now has the keys %2.").arg(Shortcuts::command(id).name, text));
            emit changed();
        }
    });
    connect(take, &QPushButton::clicked, page, [=, this] {
        const QKeySequence pressed = keys->keySequence();
        if (const QString other = Shortcuts::conflict(chosen(), pressed); !other.isEmpty())
            Shortcuts::setKeys(other, {});
        Shortcuts::setKeys(chosen(), pressed);
        update();
        emit changed();
    });
    connect(remove, &QPushButton::clicked, page, [=, this] {
        Shortcuts::setKeys(chosen(), {});
        update();
        emit changed();
    });
    connect(reset, &QPushButton::clicked, page, [=, this] {
        const QString id = chosen();
        const QString other = Shortcuts::conflict(id, Shortcuts::command(id).standard);
        if (other.isEmpty()) {
            Shortcuts::reset(id);
            update();
            emit changed();
        } else {
            keys->setKeySequence(Shortcuts::command(id).standard); // says who has them now
        }
    });
    connect(resetAll, &QPushButton::clicked, page, [=, this] {
        Shortcuts::resetAll();
        update();
        emit changed();
    });
    update();

    // Return belongs to the field with the keys.
    for (QPushButton *button : {remove, reset, resetAll, take})
        button->setAutoDefault(false);
    auto *row = new QHBoxLayout;
    row->addWidget(keys, 1);
    row->addWidget(remove);
    row->addWidget(reset);
    row->addWidget(resetAll);
    auto *noteRow = new QHBoxLayout;
    noteRow->addWidget(note, 1);
    noteRow->addWidget(take);
    layout->addWidget(filter);
    layout->addWidget(list, 1);
    layout->addLayout(row);
    layout->addLayout(noteRow);
    return page;
}

QWidget *PreferencesDialog::snippetsPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *label = new QLabel(tr("Type the word in a file and press Tab to get the text. $1, $2 and so on are the places where "
                                "Tab goes next, ${1:name} has a text to replace, and $0 is the last place."));
    label->setWordWrap(true);
    auto *list = new QTreeWidget;
    list->setObjectName(QStringLiteral("snippets"));
    list->setHeaderLabels({tr("Word"), tr("Language")});
    list->setRootIsDecorated(false);
    auto *add = new QPushButton(Icons::get(Icons::Add), tr("Add"));
    add->setObjectName(QStringLiteral("snippetAdd"));
    auto *remove = new QPushButton(tr("Remove"));
    remove->setObjectName(QStringLiteral("snippetRemove"));
    auto *word = new QLineEdit;
    word->setObjectName(QStringLiteral("snippetWord"));
    auto *language = new QComboBox;
    language->setObjectName(QStringLiteral("snippetLanguage"));
    language->addItem(tr("All languages"), QString());
    QList<Language> languages = Languages::all();
    std::sort(languages.begin(), languages.end(), [](const Language &a, const Language &b) { return a->name.compare(b->name, Qt::CaseInsensitive) < 0; });
    for (const Language &one : std::as_const(languages))
        language->addItem(one->name, one->id);
    auto *text = new QPlainTextEdit;
    text->setObjectName(QStringLiteral("snippetText"));
    text->setFont(Settings::editorFont());
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setTabStopDistance(QFontMetricsF(text->font()).horizontalAdvance(u' ') * Settings::editor().tabWidth);

    const auto entries = std::make_shared<QList<Snippets::Entry>>(Snippets::all());
    const auto showRow = [list, language](int row, const Snippets::Entry &entry) {
        QTreeWidgetItem *item = list->topLevelItem(row);
        item->setText(0, entry.word);
        const int at = language->findData(entry.language);
        item->setText(1, at < 0 ? entry.language : language->itemText(at)); // its plugin may be gone
    };
    for (qsizetype row = 0; row < entries->size(); ++row) {
        new QTreeWidgetItem(list);
        showRow(int(row), (*entries)[row]);
    }
    const auto current = [list] { return list->indexOfTopLevelItem(list->currentItem()); };
    const auto show = [=] {
        const int row = current();
        const Snippets::Entry entry = entries->value(row);
        const QSignalBlocker blockers[] = {QSignalBlocker(word), QSignalBlocker(language), QSignalBlocker(text)};
        word->setText(entry.word);
        if (language->findData(entry.language) < 0)
            language->addItem(entry.language, entry.language);
        language->setCurrentIndex(language->findData(entry.language));
        text->setPlainText(entry.text);
        for (QWidget *widget : std::initializer_list<QWidget *>{word, language, text, remove})
            widget->setEnabled(row >= 0);
    };
    const auto change = [=] {
        const int row = current();
        if (row < 0)
            return;
        // A word with spaces could not be told from the ones before it.
        (*entries)[row] = {word->text().remove(QRegularExpression(QStringLiteral("\\s"))), language->currentData().toString(), text->toPlainText()};
        showRow(row, (*entries)[row]);
        Snippets::save(*entries);
    };
    connect(list, &QTreeWidget::currentItemChanged, page, show);
    connect(word, &QLineEdit::textEdited, page, change);
    connect(language, &QComboBox::currentIndexChanged, page, change);
    connect(text, &QPlainTextEdit::textChanged, page, change);
    connect(add, &QPushButton::clicked, page, [=] {
        entries->append(Snippets::Entry());
        auto *item = new QTreeWidgetItem(list);
        showRow(int(entries->size()) - 1, entries->last());
        list->setCurrentItem(item);
        word->setFocus();
    });
    connect(remove, &QPushButton::clicked, page, [=] {
        const int row = current();
        if (row < 0)
            return;
        entries->removeAt(row);
        delete list->takeTopLevelItem(row);
        Snippets::save(*entries);
        show();
    });
    add->setAutoDefault(false);
    remove->setAutoDefault(false);
    if (list->topLevelItemCount())
        list->setCurrentItem(list->topLevelItem(0));
    show();

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch(1);
    auto *left = new QVBoxLayout;
    left->addWidget(list, 1);
    left->addLayout(buttons);
    auto *form = new QFormLayout;
    form->addRow(tr("Word:"), word);
    form->addRow(tr("Language:"), language);
    auto *right = new QVBoxLayout;
    right->addLayout(form);
    right->addWidget(text, 1);
    auto *row = new QHBoxLayout;
    row->addLayout(left, 2);
    row->addLayout(right, 3);
    layout->addWidget(label);
    layout->addLayout(row, 1);
    return page;
}

QWidget *PreferencesDialog::languagesPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *label = new QLabel(tr("The languages of your plugins use language servers for completion, errors and "
                                "navigation, and debuggers. Fide can install most of them for you, or uses the ones you have. "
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
                item->setText(2, installed && found.first().join(u' ').contains(ManagedServers::folder(server) + u'/')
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
                if (QMessageBox::question(this, tr("Remove"),
                                          tr("Remove what Fide installed for %1?").arg(names.join(QStringLiteral(", "))))
                    != QMessageBox::Yes)
                    return;
                if (const QString error = managed->remove(server); !error.isEmpty())
                    QMessageBox::warning(this, tr("Remove"), error);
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
            QMessageBox::warning(this, tr("Install"),
                                 tr("%1 could not be installed.").arg(server.name) + QStringLiteral("\n\n") + error);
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
        choose->setAutoDefault(false);
        automatic->setAutoDefault(false);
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
        choose->setAutoDefault(false);
        automatic->setAutoDefault(false);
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
    form->setContentsMargins(0, 0, 8, 0);
    area->setWidget(page);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    return area;
}
