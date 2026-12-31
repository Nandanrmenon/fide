// Pseudoconsoles came with Windows 10 1809, which Qt needs too.
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#endif

#include "pseudoterminal.h"

#include <QProcess>

#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include <qt_windows.h>

struct Pty::Private
{
    QProcess process;
    HPCON console = nullptr;
    HANDLE input = INVALID_HANDLE_VALUE;
    HANDLE output = INVALID_HANDLE_VALUE;
    STARTUPINFOEXW startup = {};
    std::vector<char> attributes;

    // The pipe can only be read by waiting for it.
    std::thread reader;
    std::mutex mutex;
    std::condition_variable taken;
    QByteArray data;
    bool closing = false; // do not wait for the user interface any longer

    void read(Pty *pty)
    {
        char buffer[16384];
        DWORD count = 0;
        while (ReadFile(output, buffer, sizeof buffer, &count, nullptr) && count) {
            std::unique_lock lock(mutex);
            taken.wait(lock, [this] { return closing || data.size() < 1 << 18; });
            const bool first = data.isEmpty();
            data.append(buffer, qsizetype(count));
            if (first && !closing)
                QMetaObject::invokeMethod(pty, [this, pty] { deliver(pty); }, Qt::QueuedConnection);
        }
    }

    void deliver(Pty *pty)
    {
        QByteArray all;
        {
            const std::lock_guard lock(mutex);
            all.swap(data);
        }
        taken.notify_one();
        if (!all.isEmpty())
            emit pty->received(all);
    }

    // Closing the console ends the programs in it. The reader has to go on meanwhile, because
    // the console wants to get rid of its last output.
    void close()
    {
        {
            const std::lock_guard lock(mutex);
            closing = true;
        }
        taken.notify_one();
        if (console)
            ClosePseudoConsole(console);
        console = nullptr;
        if (input != INVALID_HANDLE_VALUE)
            CloseHandle(input);
        input = INVALID_HANDLE_VALUE;
        if (reader.joinable())
            reader.join();
        if (output != INVALID_HANDLE_VALUE)
            CloseHandle(output);
        output = INVALID_HANDLE_VALUE;
        if (startup.lpAttributeList)
            DeleteProcThreadAttributeList(startup.lpAttributeList);
        startup.lpAttributeList = nullptr;
    }
};

namespace {

COORD toCoord(QSize size)
{
    return {SHORT(size.width()), SHORT(size.height())};
}

} // namespace

Pty::Pty(QObject *parent) : QObject(parent), d(std::make_unique<Private>())
{
    connect(&d->process, &QProcess::finished, this, [this](int code) {
        d->close();
        d->deliver(this);
        emit finished(code);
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
    d->close();
    if (d->process.state() != QProcess::NotRunning && !d->process.waitForFinished(500)) {
        d->process.kill();
        d->process.waitForFinished(1000);
    }
}

QString Pty::start(const QString &program, const QStringList &arguments, const QString &folder,
                   const QProcessEnvironment &environment, QSize size)
{
    HANDLE consoleInput = INVALID_HANDLE_VALUE, consoleOutput = INVALID_HANDLE_VALUE;
    if (!CreatePipe(&consoleInput, &d->input, nullptr, 0))
        return qt_error_string();
    if (!CreatePipe(&d->output, &consoleOutput, nullptr, 0)) {
        const QString error = qt_error_string();
        CloseHandle(consoleInput);
        d->close();
        return error;
    }
    const HRESULT result = CreatePseudoConsole(toCoord(size), consoleInput, consoleOutput, 0, &d->console);
    // The console has its own copies.
    CloseHandle(consoleInput);
    CloseHandle(consoleOutput);
    if (FAILED(result)) {
        d->console = nullptr;
        d->close();
        return qt_error_string(int(result));
    }
    d->reader = std::thread([this] { d->read(this); });

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    d->attributes.resize(bytes);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(d->attributes.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes)) {
        const QString error = qt_error_string();
        d->close();
        return error;
    }
    d->startup.lpAttributeList = list;
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, d->console, sizeof(HPCON), nullptr, nullptr)) {
        const QString error = qt_error_string();
        d->close();
        return error;
    }
    d->startup.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    // Without this the program would write to where Fide's own output goes, if that is redirected.
    d->startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;

    d->process.setProcessChannelMode(QProcess::ForwardedChannels);
    d->process.setInputChannelMode(QProcess::ForwardedInputChannel);
    d->process.setCreateProcessArgumentsModifier([this](QProcess::CreateProcessArguments *create) {
        create->startupInfo = reinterpret_cast<decltype(create->startupInfo)>(&d->startup);
        create->flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT;
        create->inheritHandles = false;
    });
    d->process.setWorkingDirectory(folder);
    d->process.setProcessEnvironment(environment);
    d->process.start(program, arguments);
    return {};
}

void Pty::write(const QByteArray &data)
{
    if (d->input == INVALID_HANDLE_VALUE)
        return;
    for (qsizetype done = 0; done < data.size();) {
        DWORD count = 0;
        if (!WriteFile(d->input, data.constData() + done, DWORD(data.size() - done), &count, nullptr) || !count)
            return;
        done += qsizetype(count);
    }
}

void Pty::resize(QSize size)
{
    if (d->console)
        ResizePseudoConsole(d->console, toCoord(size));
}
