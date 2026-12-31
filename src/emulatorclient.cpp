#include "emulatorclient.h"

#include <QDir>
#include <QFile>
#include <QNetworkProxy>
#include <QHttp2Configuration>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QtEndian>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <cerrno>
#include <signal.h>
#endif

namespace {

// ---- Protocol buffers, as far as they are needed here ----

QByteArray varint(quint64 value)
{
    QByteArray out;
    do {
        const char low = char(value & 0x7f);
        value >>= 7;
        out += value ? char(low | 0x80) : low;
    } while (value);
    return out;
}

QByteArray number(int field, quint64 value)
{
    return value ? varint(quint64(field) << 3) + varint(value) : QByteArray(); // zero is the default
}

QByteArray bytes(int field, const QByteArray &value)
{
    return varint(quint64(field) << 3 | 2) + varint(quint64(value.size())) + value;
}

struct Field {
    int id = 0;
    quint64 number = 0;
    QByteArrayView bytes;
};

// Takes the next field off the data; false at its end or if it is damaged.
bool next(QByteArrayView &data, Field &out)
{
    const auto read = [&data](quint64 &value) {
        value = 0;
        for (int shift = 0; shift < 64 && !data.isEmpty(); shift += 7) {
            const uchar byte = uchar(data.front());
            data = data.sliced(1);
            value |= quint64(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                return true;
        }
        return false;
    };
    quint64 tag = 0;
    if (!read(tag))
        return false;
    out = {int(tag >> 3), 0, {}};
    qsizetype size = 0;
    switch (tag & 7) {
    case 0: return read(out.number);
    case 1: size = 8; break;
    case 5: size = 4; break;
    case 2: {
        quint64 length = 0;
        if (!read(length) || length > quint64(data.size()))
            return false;
        size = qsizetype(length);
        break;
    }
    default: return false;
    }
    if (size > data.size())
        return false;
    out.bytes = data.first(size);
    data = data.sliced(size);
    return true;
}

// ---- Files ----

QHash<QString, QString> readIni(const QString &path)
{
    QHash<QString, QString> out;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return out;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
    for (const QString &line : lines)
        if (const qsizetype equals = line.indexOf(u'='); equals > 0)
            out[line.left(equals).trimmed()] = line.mid(equals + 1).trimmed();
    return out;
}

QString avdFolder()
{
    if (const QString home = qEnvironmentVariable("ANDROID_AVD_HOME"); !home.isEmpty())
        return home;
    if (const QString home = qEnvironmentVariable("ANDROID_USER_HOME"); !home.isEmpty())
        return home + QStringLiteral("/avd");
    return QDir::homePath() + QStringLiteral("/.android/avd");
}

// Where running emulators say how to reach them.
QString runningFolder()
{
#if defined(Q_OS_WIN)
    return qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Temp/avd/running");
#elif defined(Q_OS_MACOS)
    return QDir::homePath() + QStringLiteral("/Library/Caches/TemporaryItems/avd/running");
#else
    return qEnvironmentVariable("XDG_RUNTIME_DIR") + QStringLiteral("/avd/running");
#endif
}

bool isAlive(qint64 pid)
{
    if (pid <= 0)
        return false;
#ifdef Q_OS_WIN
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    const bool alive = process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    if (process)
        CloseHandle(process);
    return alive;
#else
    return ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

constexpr qsizetype kMaxFrame = 64 * 1024 * 1024;

} // namespace

QList<Emulator> Emulator::all()
{
    QList<Emulator> out;
    const QFileInfoList devices = QDir(avdFolder()).entryInfoList({QStringLiteral("*.ini")}, QDir::Files, QDir::Name);
    for (const QFileInfo &info : devices) {
        const auto config = readIni(readIni(info.filePath()).value(QStringLiteral("path")) + QStringLiteral("/config.ini"));
        if (config.isEmpty())
            continue;
        const QString id = info.completeBaseName();
        out << Emulator{id, config.value(QStringLiteral("avd.ini.displayname"), id),
                        QSize(config.value(QStringLiteral("hw.lcd.width")).toInt(), config.value(QStringLiteral("hw.lcd.height")).toInt()),
                        0, 0, {}};
    }
    const QFileInfoList running = QDir(runningFolder()).entryInfoList({QStringLiteral("pid_*.ini")}, QDir::Files);
    for (const QFileInfo &info : running) {
        // An emulator that was killed leaves its file behind. The name is pid_<number>.ini.
        if (!isAlive(info.completeBaseName().sliced(4).toLongLong()))
            continue;
        const auto details = readIni(info.filePath());
        for (Emulator &emulator : out) {
            if (emulator.id != details.value(QStringLiteral("avd.id")))
                continue;
            emulator.console = details.value(QStringLiteral("port.serial")).toInt();
            emulator.port = details.value(QStringLiteral("grpc.port")).toInt();
            emulator.token = details.value(QStringLiteral("grpc.token")).toLatin1();
        }
    }
    return out;
}

EmulatorClient::EmulatorClient(QObject *parent) : QObject(parent)
{
    m_network.setProxy(QNetworkProxy::NoProxy);
}

void EmulatorClient::connectTo(const Emulator &emulator)
{
    disconnect();
    m_port = emulator.port;
    m_token = emulator.token;
}

void EmulatorClient::disconnect()
{
    m_port = 0;
    m_calls.clear();
    for (QNetworkReply **reply : {&m_stream, &m_call}) {
        if (QNetworkReply *old = std::exchange(*reply, nullptr)) {
            old->QObject::disconnect(this);
            old->abort();
            old->deleteLater();
        }
    }
}

QNetworkReply *EmulatorClient::post(const QByteArray &method, const QByteArray &message)
{
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/android.emulation.control.EmulatorController/%2")
                                     .arg(m_port).arg(QLatin1StringView(method))));
    request.setAttribute(QNetworkRequest::Http2DirectAttribute, true);
    QHttp2Configuration http2; // a frame is megabytes, so the default windows would slow it down
    http2.setSessionReceiveWindowSize(32 * 1024 * 1024);
    http2.setStreamReceiveWindowSize(16 * 1024 * 1024);
    request.setHttp2Configuration(http2);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/grpc"));
    request.setRawHeader("te", "trailers");
    request.setRawHeader("authorization", "Bearer " + m_token);
    QByteArray body(5, '\0'); // not compressed, then the length
    qToBigEndian(quint32(message.size()), body.data() + 1);
    return m_network.post(request, body + message);
}

void EmulatorClient::stream(const QSize &size)
{
    if (!isConnected() || size.isEmpty())
        return;
    if (QNetworkReply *old = std::exchange(m_stream, nullptr)) {
        old->QObject::disconnect(this);
        old->abort();
        old->deleteLater();
    }
    m_buffer.clear();
    m_stream = post("streamScreenshot", number(1, 2) + number(3, quint64(size.width())) + number(4, quint64(size.height())));
    connect(m_stream, &QNetworkReply::readyRead, this, &EmulatorClient::readFrames);
    connect(m_stream, &QNetworkReply::finished, this, [this] {
        const QByteArray message = QByteArray::fromPercentEncoding(m_stream->rawHeader("grpc-message"));
        const QString reason = message.isEmpty() ? m_stream->errorString() : QString::fromUtf8(message);
        disconnect();
        emit lost(reason);
    });
}

void EmulatorClient::readFrames()
{
    m_buffer += m_stream->readAll();
    // Only the newest complete frame matters.
    QByteArrayView latest;
    qsizetype used = 0;
    while (m_buffer.size() - used >= 5) {
        const qsizetype size = qFromBigEndian<quint32>(m_buffer.constData() + used + 1);
        if (size > kMaxFrame) {
            disconnect();
            emit lost(tr("The emulator sent something unexpected."));
            return;
        }
        if (m_buffer.size() - used - 5 < size)
            break;
        latest = QByteArrayView(m_buffer).sliced(used + 5, size);
        used += 5 + size;
    }
    if (!used)
        return;

    QByteArrayView pixels;
    int width = 0, height = 0, turns = 0;
    for (Field image; next(latest, image);) {
        if (image.id == 4)
            pixels = image.bytes;
        if (image.id != 1)
            continue;
        for (Field format; next(image.bytes, format);) {
            if (format.id == 3)
                width = int(format.number);
            else if (format.id == 4)
                height = int(format.number);
            else if (format.id == 2)
                for (Field rotation; next(format.bytes, rotation);)
                    if (rotation.id == 1)
                        turns = int(rotation.number & 3);
        }
    }
    // Empty while the screen is off.
    if (width > 0 && height > 0 && width <= 16384 && height <= 16384 && pixels.size() == qsizetype(width) * height * 3)
        emit frame(QImage(reinterpret_cast<const uchar *>(pixels.data()), width, height, width * 3,
                          QImage::Format_RGB888).copy(), turns);
    // A receiver may have disconnected, which leaves the buffer alone but ends the stream.
    m_buffer.remove(0, used);
}

void EmulatorClient::enqueue(const Call &call)
{
    if (!isConnected())
        return;
    if (call.isMove && !m_calls.isEmpty() && m_calls.last().isMove)
        m_calls.last() = call; // the finger is already somewhere else
    else
        m_calls.enqueue(call);
    sendNext();
}

void EmulatorClient::sendNext()
{
    if (m_call || m_calls.isEmpty())
        return;
    const Call call = m_calls.dequeue();
    m_call = post(call.method, call.message);
    connect(m_call, &QNetworkReply::finished, this, [this] {
        std::exchange(m_call, nullptr)->deleteLater();
        sendNext();
    });
}

void EmulatorClient::touch(QPoint position, Touch phase)
{
    const QByteArray finger = number(1, quint64(qMax(0, position.x()))) + number(2, quint64(qMax(0, position.y())))
        + number(4, phase == Release ? 0 : 1);
    enqueue({"sendTouch", bytes(1, finger), phase == Move});
}

QPointF EmulatorClient::unrotated(QPointF position, int turns)
{
    const auto [x, y] = position;
    switch (turns & 3) {
    case 1: return {1 - y, x};
    case 2: return {1 - x, 1 - y};
    case 3: return {y, 1 - x};
    default: return position;
    }
}

void EmulatorClient::key(const QString &name)
{
    enqueue({"sendKey", number(2, 2) + bytes(4, name.toUtf8()), false});
}

void EmulatorClient::type(const QString &text)
{
    enqueue({"sendKey", bytes(5, text.toUtf8()), false});
}

void EmulatorClient::rotate(int turns)
{
    // The third number is the rotation of the device in its own plane, in degrees.
    constexpr float degrees[] = {0, 90, 180, -90};
    QByteArray values(12, '\0');
    qToLittleEndian(degrees[turns & 3], values.data() + 8);
    enqueue({"setPhysicalModel", number(1, 1) + bytes(3, bytes(1, values)) + number(4, 1), false}); // 1: at once
}

void EmulatorClient::keepAlive()
{
    enqueue({"getStatus", {}, false});
}
