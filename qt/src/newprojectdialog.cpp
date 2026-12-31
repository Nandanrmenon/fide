#include "newprojectdialog.h"

#include "settings.h"
#include "tools.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>

namespace {

struct Kind {
    const char *name;
    const char *program;
    const char *arguments; // %1 is the project name
};

// Flutter comes first and has its own options.
constexpr Kind kKinds[] = {
    {"Flutter", "flutter", ""},
    {"Dart command line", "dart", "create %1"},
    {"React (Vite, TypeScript)", "npm", "create -y vite@latest %1 -- --template react-ts --no-interactive"},
    {"Vue (Vite, TypeScript)", "npm", "create -y vite@latest %1 -- --template vue-ts --no-interactive"},
    {"Svelte (Vite, TypeScript)", "npm", "create -y vite@latest %1 -- --template svelte-ts --no-interactive"},
    {"Rust", "cargo", "new %1"},
    {".NET console", "dotnet", "new console -o %1"},
    {"ASP.NET web API", "dotnet", "new webapi -o %1"},
};

} // namespace

NewProjectDialog::NewProjectDialog(QWidget *parent)
    : QDialog(parent), m_kind(new QComboBox), m_name(new QLineEdit), m_location(new QLineEdit),
      m_flutterOptions(new QWidget), m_organization(new QLineEdit(QStringLiteral("com.example"))),
      m_template(new QComboBox), m_problem(new QLabel)
{
    setWindowTitle(tr("New Project"));
    for (int i = 0; i < int(std::size(kKinds)); ++i)
        if (!Tools::find(QString::fromLatin1(kKinds[i].program)).isEmpty())
            m_kind->addItem(QString::fromLatin1(kKinds[i].name), i);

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

    for (const char *name : {"app", "package", "plugin", "skeleton"})
        m_template->addItem(QString::fromLatin1(name));
    auto *grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    for (const char *name : {"android", "ios", "web", "linux", "macos", "windows"}) {
        auto *box = new QCheckBox(QString::fromLatin1(name));
        box->setChecked(true);
        grid->addWidget(box, int(m_platforms.size()) / 3, int(m_platforms.size()) % 3);
        m_platforms << box;
    }
    auto *platforms = new QWidget;
    platforms->setLayout(grid);
    auto *flutter = new QFormLayout(m_flutterOptions);
    flutter->setContentsMargins(0, 0, 0, 0);
    flutter->addRow(tr("Organization:"), m_organization);
    flutter->addRow(tr("Template:"), m_template);
    flutter->addRow(tr("Platforms:"), platforms);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *form = new QFormLayout(this);
    form->addRow(tr("Type:"), m_kind);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Location:"), locationRow);
    form->addRow(m_flutterOptions);
    form->addRow(m_problem);
    form->addRow(buttons);
    resize(520, 0);

    connect(m_kind, &QComboBox::currentIndexChanged, this, &NewProjectDialog::updateState);
    connect(m_template, &QComboBox::currentIndexChanged, this, &NewProjectDialog::updateState);
    for (QLineEdit *edit : {m_name, m_location, m_organization})
        connect(edit, &QLineEdit::textChanged, this, &NewProjectDialog::updateState);
    for (QCheckBox *box : std::as_const(m_platforms))
        connect(box, &QCheckBox::toggled, this, &NewProjectDialog::updateState);
    m_name->setFocus();
    updateState();
}

int NewProjectDialog::kind() const
{
    return m_kind->count() ? m_kind->currentData().toInt() : -1;
}

void NewProjectDialog::updateState()
{
    const int current = kind();
    const bool flutter = current == 0;
    const bool package = m_template->currentText() == u"package";
    m_flutterOptions->setVisible(flutter);
    bool anyPlatform = package;
    for (QCheckBox *box : std::as_const(m_platforms)) {
        box->setEnabled(!package);
        anyPlatform = anyPlatform || box->isChecked();
    }

    // Flutter and Dart use the name as an identifier.
    static const QRegularExpression identifier(QStringLiteral("^[a-z][a-z0-9_]*$"));
    static const QRegularExpression simple(QStringLiteral("^[A-Za-z][A-Za-z0-9_-]*$"));
    static const QRegularExpression domain(QStringLiteral("^[a-zA-Z][\\w-]*(\\.[a-zA-Z][\\w-]*)*$"));
    const QString name = m_name->text();
    QString problem;
    if (current < 0)
        problem = tr("Nothing that can create projects was found. Install Flutter, Node.js, Rust or .NET.");
    else if (name.isEmpty())
        problem = tr("Enter a name.");
    else if (current <= 1 && !identifier.match(name).hasMatch())
        problem = tr("Use lower case letters, digits and underscores, such as my_app.");
    else if (!simple.match(name).hasMatch())
        problem = tr("Use letters, digits, dashes and underscores.");
    else if (!QFileInfo(m_location->text()).isDir())
        problem = tr("The location does not exist.");
    else if (QFileInfo::exists(projectFolder()))
        problem = tr("There is already something called %1 there.").arg(name);
    else if (flutter && !domain.match(m_organization->text()).hasMatch())
        problem = tr("The organization should look like com.example.");
    else if (flutter && !anyPlatform)
        problem = tr("Choose at least one platform.");
    m_problem->setText(problem);
    m_create->setEnabled(problem.isEmpty());
}

QString NewProjectDialog::projectFolder() const
{
    return QDir(QDir::fromNativeSeparators(m_location->text())).filePath(m_name->text());
}

Command NewProjectDialog::command() const
{
    const Kind &k = kKinds[kind()];
    QStringList arguments;
    if (kind() == 0) {
        arguments << QStringLiteral("create") << QStringLiteral("--org=") + m_organization->text()
                  << QStringLiteral("--template=") + m_template->currentText();
        if (m_template->currentText() != u"package") {
            QStringList platforms;
            for (const QCheckBox *box : m_platforms)
                if (box->isChecked())
                    platforms << box->text();
            arguments << QStringLiteral("--platforms=") + platforms.join(u',');
        }
        arguments << m_name->text();
    } else {
        arguments = QString::fromLatin1(k.arguments).arg(m_name->text()).split(u' ');
    }
    return {tr("Create %1").arg(m_name->text()), QString::fromLatin1(k.program), arguments,
            QFileInfo(projectFolder()).path(), {}};
}
