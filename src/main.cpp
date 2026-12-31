#include "mainwindow.h"
#include "settings.h"
#include "welcomewindow.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>

int main(int argc, char *argv[])
{
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts); // for the browser, if it is used
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Fide"));
    QApplication::setApplicationVersion(QStringLiteral(FIDE_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.nahnah.Fide"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/fide.svg")));
    Settings::applyColorScheme();

    // `fide <folder>` opens that project directly.
    const QStringList arguments = QApplication::arguments();
    if (arguments.size() > 1 && QFileInfo(arguments[1]).isDir()) {
        auto *window = new MainWindow;
        window->openProject(arguments[1]);
        window->show();
    } else {
        (new WelcomeWindow)->show();
    }
    return QApplication::exec();
}
