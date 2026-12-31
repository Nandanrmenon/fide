#include "newprojectdialog.h"

#include "plugins.h"
#include "settings.h"
#include "tools.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>

QString NewProject::writeFiles() const
{
    for (auto it = files.begin(); it != files.end(); ++it) {
        const QString path = QDir::cleanPath(folder + u'/' + it.key());
        if (!path.startsWith(folder + u'/')) // a plugin must not write anywhere else
            return NewProjectDialog::tr("The template has a file outside the project: %1").arg(it.key());
        QFile file(path);
        if (!QDir().mkpath(QFileInfo(path).path()) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
            || file.write(it.value().toUtf8()) < 0)
            return QStringLiteral("%1: %2").arg(path, file.errorString());
    }
    return {};
}

NewProjectDialog::NewProjectDialog(QWidget *parent)
    : QDialog(parent), m_filter(new QLineEdit), m_list(new QTreeWidget), m_about(new QLabel), m_name(new QLineEdit),
      m_location(new QLineEdit), m_form(new QFormLayout), m_problem(new QLabel)
{
    setWindowTitle(tr("New Project"));
    m_name->setObjectName(QStringLiteral("name"));
    m_location->setObjectName(QStringLiteral("location"));
    m_filter->setPlaceholderText(tr("Search templates…"));
    m_filter->setClearButtonEnabled(true);
    m_list->setHeaderHidden(true);
    m_list->setIndentation(12);
    m_list->setRootIsDecorated(false);

    // Installed plugins first, then all others under their category.
    QHash<QString, QTreeWidgetItem *> groups;
    const auto add = [&](const Plugin &plugin, const QString &group) {
        for (const QJsonValue &entry : plugin.data[u"templates"].toArray()) {
            QTreeWidgetItem *&heading = groups[group];
            if (!heading) {
                heading = new QTreeWidgetItem(m_list, {group});
                heading->setFlags(Qt::ItemIsEnabled);
                QFont bold = m_list->font();
                bold.setBold(true);
                heading->setFont(0, bold);
                heading->setExpanded(true);
            }
            auto *item = new QTreeWidgetItem(heading, {entry[u"name"].toString()});
            item->setData(0, Qt::UserRole, int(m_templates.size()));
            m_templates << Template{plugin.id, plugin.name, Plugins::isInstalled(plugin.id), entry.toObject()};
        }
    };
    for (const Plugin &plugin : Plugins::installed())
        add(plugin, tr("Your plugins"));
    for (const QString &category : {QStringLiteral("Frameworks"), QStringLiteral("Languages")})
        for (const Plugin &plugin : Plugins::all())
            if (!Plugins::isInstalled(plugin.id) && plugin.category == category)
                add(plugin, category);
    for (const Plugin &plugin : Plugins::all())
        if (!Plugins::isInstalled(plugin.id) && plugin.category != u"Frameworks" && plugin.category != u"Languages")
            add(plugin, plugin.category);

    const QStringList recent = Settings::recentProjects();
    m_location->setText(QDir::toNativeSeparators(recent.isEmpty() ? QDir::homePath() : QFileInfo(recent.first()).path()));
    auto *browse = new QPushButton(tr("Browse…"));
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Create Project In"), m_location->text());
        if (!path.isEmpty())
            m_location->setText(QDir::toNativeSeparators(path));
    });
    auto *locationRow = new QHBoxLayout;
    locationRow->addWidget(m_location, 1);
    locationRow->addWidget(browse);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_about->setWordWrap(true);
    m_problem->setWordWrap(true);
    m_form->addRow(m_about);
    m_form->addRow(tr("Name:"), m_name);
    m_form->addRow(tr("Location:"), locationRow);
    m_form->addRow(m_problem);
    auto *left = new QVBoxLayout;
    left->addWidget(m_filter);
    left->addWidget(m_list, 1);
    auto *columns = new QHBoxLayout;
    columns->addLayout(left, 2);
    columns->addLayout(m_form, 3);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addWidget(buttons);
    resize(820, 480);

    connect(m_filter, &QLineEdit::textChanged, this, &NewProjectDialog::applyFilter);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &NewProjectDialog::showOptions);
    for (QLineEdit *edit : {m_name, m_location})
        connect(edit, &QLineEdit::textChanged, this, &NewProjectDialog::updateState);
    applyFilter();
    m_name->setFocus();
}

void NewProjectDialog::applyFilter()
{
    const QString text = m_filter->text().trimmed();
    QTreeWidgetItem *first = nullptr;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *heading = m_list->topLevelItem(i);
        bool any = false;
        for (int j = 0; j < heading->childCount(); ++j) {
            QTreeWidgetItem *item = heading->child(j);
            const Template &entry = m_templates[item->data(0, Qt::UserRole).toInt()];
            const bool match = item->text(0).contains(text, Qt::CaseInsensitive)
                || entry.pluginName.contains(text, Qt::CaseInsensitive);
            item->setHidden(!match);
            any = any || match;
            if (match && !first)
                first = item;
        }
        heading->setHidden(!any);
    }
    if (!m_list->currentItem() || m_list->currentItem()->isHidden())
        m_list->setCurrentItem(first);
}

void NewProjectDialog::select(const QString &name)
{
    const QList<QTreeWidgetItem *> found = m_list->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
    if (!found.isEmpty())
        m_list->setCurrentItem(found.first());
}

NewProjectDialog::Template NewProjectDialog::current() const
{
    const QTreeWidgetItem *item = m_list->currentItem();
    return item && item->parent() ? m_templates[item->data(0, Qt::UserRole).toInt()] : Template();
}

void NewProjectDialog::showOptions()
{
    m_options.clear();
    if (m_optionArea)
        m_form->removeRow(m_optionArea);
    m_optionArea = nullptr;
    const Template chosen = current();
    QStringList about;
    if (const QString description = chosen.json[u"description"].toString(); !description.isEmpty())
        about << description;
    if (!chosen.plugin.isEmpty() && !chosen.installed)
        about << tr("This also installs the %1 plugin.").arg(chosen.pluginName);
    m_about->setText(about.join(u' '));
    m_about->setVisible(!about.isEmpty());
    const QJsonArray options = chosen.json[u"options"].toArray();
    if (!options.isEmpty()) {
        m_optionArea = new QWidget;
        auto *form = new QFormLayout(m_optionArea);
        form->setContentsMargins(0, 0, 0, 0);
        for (const QJsonValue &value : options) {
            Option option;
            option.json = value.toObject();
            if (const QJsonArray flags = option.json[u"flags"].toArray(); !flags.isEmpty()) {
                option.widget = new QWidget;
                auto *grid = new QGridLayout(option.widget);
                grid->setContentsMargins(0, 0, 0, 0);
                for (const QJsonValue &flag : flags) {
                    auto *box = new QCheckBox(flag.toString());
                    box->setChecked(true);
                    connect(box, &QCheckBox::toggled, this, &NewProjectDialog::updateState);
                    grid->addWidget(box, int(option.flags.size()) / 3, int(option.flags.size()) % 3);
                    option.flags << box;
                }
            } else if (const QJsonArray choices = option.json[u"choices"].toArray(); !choices.isEmpty()) {
                option.widget = option.choice = new QComboBox;
                for (const QJsonValue &choice : choices)
                    option.choice->addItem(choice.toString());
                connect(option.choice, &QComboBox::currentIndexChanged, this, &NewProjectDialog::updateState);
            } else {
                option.widget = option.text = new QLineEdit(option.json[u"value"].toString());
                connect(option.text, &QLineEdit::textChanged, this, &NewProjectDialog::updateState);
            }
            form->addRow(option.json[u"name"].toString() + u':', option.widget);
            m_options << option;
        }
        m_form->insertRow(3, m_optionArea);
    }
    updateState();
}

QString NewProjectDialog::Option::value() const
{
    if (text)
        return text->text().trimmed();
    if (choice)
        return choice->currentText();
    QStringList chosen;
    for (const QCheckBox *box : flags)
        if (box->isChecked())
            chosen << box->text();
    return chosen.join(u',');
}

// An option may only make sense together with certain values of another one.
bool NewProjectDialog::isUsed(const Option &option) const
{
    const QJsonObject unless = option.json[u"unless"].toObject();
    for (const Option &other : m_options)
        if (!unless.isEmpty() && other.json[u"id"] == unless[u"option"] && other.value() == unless[u"value"].toString())
            return false;
    return true;
}

bool NewProjectDialog::isAvailable(const QString &program) const
{
    // Where to look may only be known once the plugin is installed, so give it the benefit of the doubt.
    return !current().installed || !Tools::find(program).isEmpty();
}

void NewProjectDialog::updateState()
{
    const QJsonObject entry = current().json;
    static const QRegularExpression simple(QStringLiteral("^[A-Za-z][A-Za-z0-9_-]*$"));
    const QString pattern = entry[u"namePattern"].toString();
    const QString program = Command::parse({}, entry[u"command"].toString(), {}).program;
    const QString name = m_name->text();
    QString problem;
    if (entry.isEmpty())
        problem = tr("Choose a template.");
    else if (!program.isEmpty() && !isAvailable(program))
        problem = tr("This needs %1, which was not found.").arg(program) + u' '
            + (Tools::hint(program).isEmpty() ? tr("Is it installed?") : Tools::hint(program));
    else if (name.isEmpty())
        problem = tr("Enter a name.");
    else if (!pattern.isEmpty() && !QRegularExpression(pattern).match(name).hasMatch())
        problem = entry[u"nameHint"].toString();
    else if (!simple.match(name).hasMatch())
        problem = tr("Use letters, digits, dashes and underscores.");
    else if (!QFileInfo(m_location->text()).isDir())
        problem = tr("The location does not exist.");
    else if (QFileInfo::exists(projectFolder()))
        problem = tr("There is already something called %1 there.").arg(name);
    for (const Option &option : std::as_const(m_options)) {
        const bool used = isUsed(option);
        option.widget->setEnabled(used);
        if (!used || !problem.isEmpty())
            continue;
        const QString valid = option.json[u"pattern"].toString();
        if (!option.flags.isEmpty() && option.value().isEmpty())
            problem = tr("%1: choose at least one.").arg(option.json[u"name"].toString());
        else if (!valid.isEmpty() && !QRegularExpression(valid).match(option.value()).hasMatch())
            problem = option.json[u"hint"].toString();
    }
    m_problem->setText(problem);
    m_create->setEnabled(problem.isEmpty() && !entry.isEmpty());
}

QString NewProjectDialog::projectFolder() const
{
    return QDir(QDir::fromNativeSeparators(m_location->text())).filePath(m_name->text());
}

NewProject NewProjectDialog::project() const
{
    const Template chosen = current();
    const QJsonObject entry = chosen.json;
    QStringList options;
    for (const Option &option : m_options)
        if (isUsed(option))
            for (const QVariant &argument : option.json[u"argument"].isArray() ? option.json[u"argument"].toArray().toVariantList()
                                                                              : QVariantList{option.json[u"argument"].toString()})
                options << argument.toString().replace(QStringLiteral("${value}"), option.value());
    NewProject out;
    out.folder = QDir::cleanPath(projectFolder());
    out.plugin = chosen.plugin;
    const QJsonObject files = entry[u"files"].toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        // Text, or a list of lines.
        QString content = it->toString();
        for (const QJsonValue &line : it->toArray())
            content += line.toString() + u'\n';
        const auto fill = [this](QString text) { return text.replace(QStringLiteral("${name}"), m_name->text()); };
        out.files[fill(it.key())] = fill(content);
    }
    out.command = Command::parse(tr("Create %1").arg(m_name->text()), entry[u"command"].toString(),
                                 files.isEmpty() ? QFileInfo(out.folder).path() : out.folder)
                      .with({{QStringLiteral("name"), {m_name->text()}}, {QStringLiteral("options"), options}});
    return out;
}
