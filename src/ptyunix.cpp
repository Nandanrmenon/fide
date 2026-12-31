#include "pseudoterminal.h"

#include <QProcess>
#include <QSocketNotifier>
#include <QTimer>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#ifdef Q_OS_MACOS
#include <util.h>
#else
#include <pty.h>
#endif

struct Pty::Private
{
    QProcess process;
    int master = -1;
    std::unique_ptr<QSocketNotifier> readable;
    std::unique_ptr<QSocketNotifier> writable;
    QTimer again; // reads once more after the terminal seemed closed
    QByteArray pending; // the program does not take input as fast as it is pasted

    // Returns false when there is nothing more for now, or ever.
    bool read(QByteArray *data)
    {
        char buffer[16384];
        const ssize_t count = ::read(master, buffer, sizeof buffer);
        const int error = errno;
        if (count > 0) {
            data->append(buffer, count);
            return true;
        }
        // Either the program closed the terminal, and QProcess reports its end, or nobody has it open just now.
        if (count == 0 || (error != EAGAIN && error != EINTR)) {
            if (qEnvironmentVariableIsSet("FIDE_DEBUG_TERMINAL"))
                qWarning("terminal: read %d, %s", int(count), count ? std::strerror(error) : "end");
            readable->setEnabled(false);
            again.start();
        }
        return false;
    }

    void flush()
    {
        while (!pending.isEmpty()) {
            const ssize_t count = ::write(master, pending.constData(), size_t(pending.size()));
            const int error = errno;
            if (count > 0) {
                pending.remove(0, count);
            } else if (count < 0 && error == EINTR) {
                continue;
            } else {
                if (qEnvironmentVariableIsSet("FIDE_DEBUG_TERMINAL"))
                    qWarning("terminal: wrote %d of %d, %s", int(count), int(pending.size()), std::strerror(error));
                if (count < 0 && error != EAGAIN)
                    pending.clear();
                break;
            }
        }
        writable->setEnabled(!pending.isEmpty());
    }

    void close()
    {
        again.stop();
        readable.reset();
        writable.reset();
        if (master >= 0)
            ::close(master);
        master = -1;
    }
};

Pty::Pty(QObject *parent) : QObject(parent), d(std::make_unique<Private>())
{
    d->again.setSingleShot(true);
    d->again.setInterval(200);
    connect(&d->again, &QTimer::timeout, this, [this] {
        if (d->readable)
            d->readable->setEnabled(true);
    });
    connect(&d->process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        QByteArray rest;
        while (rest.size() < 1 << 20 && d->read(&rest)) { }
        d->close(); // hangs up on what still runs in the background
        if (!rest.isEmpty())
            emit received(rest);
        emit finished(status == QProcess::NormalExit ? code : 128 + code);
    });
    connect(&d->process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        d->close();
        emit received(d->process.errorString().toUtf8());
        emit finished(-1);
    });
}

Pty::~Pty()
{
    d->process.disconnect(this);
    const pid_t pid = pid_t(d->process.processId());
    d->close();
    if (d->process.state() == QProcess::NotRunning)
        return;
    if (pid > 0)
        ::kill(-pid, SIGHUP);
    if (!d->process.waitForFinished(500)) {
        if (pid > 0)
            ::kill(-pid, SIGKILL);
        d->process.waitForFinished(1000);
    }
}

QString Pty::start(const QString &program, const QStringList &arguments, const QString &folder,
                   const QProcessEnvironment &environment, QSize size)
{
    int slave = -1;
    if (::openpty(&d->master, &slave, nullptr, nullptr, nullptr) != 0)
        return QString::fromLocal8Bit(std::strerror(errno));
    // Other programs Fide starts must not get hold of it.
    ::fcntl(d->master, F_SETFD, FD_CLOEXEC);
    ::fcntl(slave, F_SETFD, FD_CLOEXEC);
    ::fcntl(d->master, F_SETFL, ::fcntl(d->master, F_GETFL) | O_NONBLOCK);
#ifdef IUTF8
    termios modes;
    if (::tcgetattr(slave, &modes) == 0) {
        modes.c_iflag |= IUTF8; // Backspace removes whole characters
        ::tcsetattr(slave, TCSANOW, &modes);
    }
#endif
    resize(size);

    d->readable = std::make_unique<QSocketNotifier>(d->master, QSocketNotifier::Read);
    connect(d->readable.get(), &QSocketNotifier::activated, this, [this] {
        // Not everything at once, so that Ctrl+C gets through to a program that prints a lot.
        QByteArray data;
        while (data.size() < 65536 && d->read(&data)) { }
        if (!data.isEmpty())
            emit received(data);
    });
    d->writable = std::make_unique<QSocketNotifier>(d->master, QSocketNotifier::Write);
    d->writable->setEnabled(false);
    connect(d->writable.get(), &QSocketNotifier::activated, this, [this] { d->flush(); });

    d->process.setProcessChannelMode(QProcess::ForwardedChannels);
    d->process.setInputChannelMode(QProcess::ForwardedInputChannel);
    d->process.setUnixProcessParameters(QProcess::UnixProcessFlag::ResetSignalHandlers
                                        | QProcess::UnixProcessFlag::CloseFileDescriptors);
    // Runs in the new process, where only simple system calls are safe.
    d->process.setChildProcessModifier([slave] {
        ::setsid();
        ::ioctl(slave, TIOCSCTTY, 0);
        for (int fd = 0; fd < 3; ++fd)
            ::dup2(slave, fd);
    });
    d->process.setWorkingDirectory(folder);
    d->process.setProcessEnvironment(environment);
    d->process.start(program, arguments);
    ::close(slave); // the program has its own by now
    return {};
}

void Pty::write(const QByteArray &data)
{
    if (d->master < 0)
        return;
    d->pending += data;
    d->flush();
}

void Pty::resize(QSize size)
{
    if (d->master < 0)
        return;
    winsize ws = {};
    ws.ws_col = static_cast<unsigned short>(size.width());
    ws.ws_row = static_cast<unsigned short>(size.height());
    ::ioctl(d->master, TIOCSWINSZ, &ws);
}
