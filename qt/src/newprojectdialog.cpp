#include "newprojectdialog.h"

#include "plugins.h"
#include "pluginsdialog.h"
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

NewProjectDialog::NewProjectDialog(QWidget *parent)
    : QDialog(parent), m_kind(new QComboBox), m_name(new QLineEdit), m_location(new QLineEdit),
      m_form(new QFormLayout(this)), m_problem(new QLabel)
{
    setWindowTitle(tr("New Project"));
    m_name->setObjectName(QStringLiteral("name"));
    m_location->setObjectName(QStringLiteral("location"));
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
    auto *more = new QPushButton(tr("Plugins…"));
    more->setToolTip(tr("Plugins add project types"));
    connect(more, &QPushButton::clicked, this, [this] {
        if (PluginsDialog::manage(this))
            fillTemplates();
    });
    auto *kindRow = new QHBoxLayout;
    kindRow->addWidget(m_kind, 1);
    kindRow->addWidget(more);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_problem->setWordWrap(true);
    m_form->addRow(tr("Type:"), kindRow);
    m_form->addRow(tr("Name:"), m_name);
    m_form->addRow(tr("Location:"), locationRow);
    m_form->addRow(m_problem);
    m_form->addRow(buttons);
    resize(540, 0);

    connect(m_kind, &QComboBox::currentIndexChanged, this, &NewProjectDialog::showOptions);
    for (QLineEdit *edit : {m_name, m_location})
        connect(edit, &QLineEdit::textChanged, this, &NewProjectDialog::updateState);
    fillTemplates();
    m_name->setFocus();
}

void NewProjectDialog::fillTemplates()
{
    {
        const QSignalBlocker blocker(m_kind);
        m_templates = Plugins::entries(QStringLiteral("templates"));
        m_kind->clear();
        for (const QJsonObject &entry : std::as_const(m_templates))
            m_kind->addItem(entry[u"name"].toString());
    }
    showOptions();
}

QJsonObject NewProjectDialog::current() const
{
    return m_templates.value(m_kind->currentIndex());
}

void NewProjectDialog::showOptions()
{
    m_options.clear();
    if (m_optionArea)
        m_form->removeRow(m_optionArea);
    m_optionArea = nullptr;
    const QJsonArray options = current()[u"options"].toArray();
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

void NewProjectDialog::updateState()
{
    const QJsonObject entry = current();
    static const QRegularExpression simple(QStringLiteral("^[A-Za-z][A-Za-z0-9_-]*$"));
    const QString pattern = entry[u"namePattern"].toString();
    const QString program = Command::parse({}, entry[u"command"].toString(), {}).program;
    const QString name = m_name->text();
    QString problem;
    if (entry.isEmpty())
        problem = tr("Project types come from plugins. Choose Plugins… to install one.");
    else if (Tools::find(program).isEmpty())
        problem = tr("This needs %1, which was not found. Is it installed?").arg(program);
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

Command NewProjectDialog::command() const
{
    QStringList options;
    for (const Option &option : m_options)
        if (isUsed(option))
            options << option.json[u"argument"].toString().replace(QStringLiteral("${value}"), option.value());
    return Command::parse(tr("Create %1").arg(m_name->text()), current()[u"command"].toString(),
                          QFileInfo(projectFolder()).path())
        .with({{QStringLiteral("name"), {m_name->text()}}, {QStringLiteral("options"), options}});
}
