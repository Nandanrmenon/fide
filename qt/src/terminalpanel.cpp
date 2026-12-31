#include "terminalpanel.h"

#include "terminalview.h"
#include "tools.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QToolButton>

#ifdef Q_OS_UNIX
#include <pwd.h>
#include <unistd.h>
#endif

TerminalPanel::TerminalPanel(QWidget *parent) : QTabWidget(parent)
{
    setDocumentMode(true);
    setTabsClosable(true);
    setMovable(true);
    auto *add = new QToolButton;
    add->setText(QStringLiteral("+"));
    add->setAutoRaise(true);
    add->setToolTip(tr("New Terminal"));
    connect(add, &QToolButton::clicked, this, [this] { open()->setFocus(); });
    setCornerWidget(add);
    connect(this, &QTabWidget::tabCloseRequested, this, [this](int index) { closeTerminal(widget(index)); });
}

TerminalPanel::~TerminalPanel()
{
    closeAll();
}

QStringList TerminalPanel::shell()
{
#ifdef Q_OS_WIN
    for (const QString &name : {QStringLiteral("pwsh"), QStringLiteral("powershell")})
        if (const QString found = QStandardPaths::findExecutable(name); !found.isEmpty())
            return {found, QStringLiteral("-NoLogo")};
    return {qEnvironmentVariable("COMSPEC", QStringLiteral("cmd.exe"))};
#else
    QString path = qEnvironmentVariable("SHELL");
    if (!QFileInfo(path).isExecutable()) {
        const passwd *user = ::getpwuid(::getuid());
        path = user ? QFile::decodeName(user->pw_shell) : QString();
    }
    if (!QFileInfo(path).isExecutable())
        path = QStringLiteral("/bin/sh");
#ifdef Q_OS_MACOS
    return {path, QStringLiteral("-l")}; // the PATH is set up in the login files there
#else
    return {path};
#endif
#endif
}

void TerminalPanel::setTerminalFont(const QFont &font)
{
    m_font = font;
    for (int i = 0; i < count(); ++i)
        static_cast<TerminalView *>(widget(i))->setTerminalFont(font);
}

TerminalView *TerminalPanel::current() const
{
    return static_cast<TerminalView *>(currentWidget());
}

TerminalView *TerminalPanel::open()
{
    QStringList command = shell();
    const QString program = command.takeFirst();
    QProcessEnvironment environment = Tools::environment();
    environment.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
    environment.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
    environment.remove(QStringLiteral("COLUMNS"));
    environment.remove(QStringLiteral("LINES"));
    // Here the user can answer when Git asks for a password.
    if (!qEnvironmentVariableIsSet("GIT_TERMINAL_PROMPT"))
        environment.remove(QStringLiteral("GIT_TERMINAL_PROMPT"));

    auto *view = new TerminalView;
    view->setTerminalFont(m_font);
    setCurrentIndex(addTab(view, QFileInfo(program).completeBaseName()));
    connect(view, &TerminalView::settled, this, &TerminalPanel::settled);
    connect(view, &TerminalView::titleChanged, this, [this, view] {
        setTabToolTip(indexOf(view), view->title().toHtmlEscaped());
    });
    connect(view, &TerminalView::finished, this, [this, view](bool failed) {
        emit settled();
        if (!failed)
            closeTerminal(view);
    });
    const bool exists = !m_folder.isEmpty() && QFileInfo(m_folder).isDir();
    view->start(program, command, exists ? m_folder : QDir::homePath(), environment);
    return view;
}

void TerminalPanel::activate()
{
    (count() ? current() : open())->setFocus();
}

void TerminalPanel::closeTerminal(QWidget *view)
{
    const bool focused = view->hasFocus();
    removeTab(indexOf(view));
    view->hide();
    view->deleteLater(); // it may be the one that is telling us that its shell ended
    if (!count())
        emit emptied();
    else if (focused)
        current()->setFocus();
}

void TerminalPanel::closeAll()
{
    while (count()) {
        QWidget *view = widget(0);
        removeTab(0);
        delete view;
    }
}
