#include "mainwindow.h"
#include "releasenotes.h"
#include "settings.h"
#include "updates.h"
#include "welcomewindow.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QMessageBox>

int main(int argc, char *argv[])
{
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts); // for the browser, if it is used
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Fide"));
    QApplication::setApplicationVersion(QStringLiteral(FIDE_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.nahnah.Fide"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/fide.svg")));
    Settings::applyColorScheme();

    const QString notes = ReleaseNotes::unseen();
    QStringList projects = Updates::projectsToOpen();
    // `fide <folder>` opens that project directly.
    const QStringList arguments = QApplication::arguments();
    if (arguments.size() > 1)
        projects = {arguments[1]};
    QWidget *first = nullptr;
    for (const QString &project : std::as_const(projects)) {
        if (!QFileInfo(project).isDir())
            continue;
        auto *window = new MainWindow;
        window->openProject(project);
        window->show();
        first = first ? first : window;
    }
    if (!first) {
        first = new WelcomeWindow;
        first->show();
    }
    if (!notes.isEmpty()) {
        auto *dialog = new ReleaseNotes(notes, QApplication::translate("ReleaseNotes", "What Is New in Fide"), first);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    }

    const int code = QApplication::exec();
    if (const QString error = Updates::instance()->finish(); !error.isEmpty())
        QMessageBox::warning(nullptr, QApplication::translate("Updates", "Fide was not updated"), error);
    return code;
}
