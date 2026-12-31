#pragma once

#include <QImage>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QQueue>
#include <QSize>

class QNetworkReply;

// An Android virtual device, running or not.
struct Emulator {
    QString id;
    QString name;
    QSize screen; // in its natural orientation
    int console = 0; // 0 if it is not running; also its adb name, emulator-<console>
    int port = 0; // of its control service
    QByteArray token; // empty if it only talks to the program that started it

    // All virtual devices, the running ones with their connection details.
    static QList<Emulator> all();
};

// Shows and controls a running emulator through its gRPC service: HTTP/2 requests whose
// bodies are length-prefixed protocol buffers. The messages are described in
// emulator/lib/emulator_controller.proto in the Android SDK.
class EmulatorClient : public QObject
{
    Q_OBJECT

public:
    explicit EmulatorClient(QObject *parent = nullptr);

    void connectTo(const Emulator &emulator);
    void disconnect();
    bool isConnected() const { return m_port != 0; }

    // Asks for frames that fit into this size, whenever the screen changes.
    void stream(const QSize &size);
    enum Touch { Press, Move, Release };
    // In pixels of the natural orientation.
    void touch(QPoint position, Touch phase);
    // Turns a position in a rotated picture into the natural orientation; both go from 0 to 1.
    static QPointF unrotated(QPointF position, int turns);
    // A key such as "GoBack" or "Enter".
    void key(const QString &name);
    void type(const QString &text);
    // Quarter turns, counterclockwise.
    void rotate(int turns);
    // Keeps an emulator that ends without a viewer alive.
    void keepAlive();

signals:
    // turns: how the picture is rotated compared to the natural orientation.
    void frame(const QImage &image, int turns);
    void lost(const QString &reason);

private:
    struct Call {
        QByteArray method;
        QByteArray message;
        bool isMove = false;
    };
    QNetworkReply *post(const QByteArray &method, const QByteArray &message);
    void enqueue(const Call &call);
    void sendNext();
    void readFrames();

    QNetworkAccessManager m_network;
    int m_port = 0;
    QByteArray m_token;
    QNetworkReply *m_stream = nullptr;
    QByteArray m_buffer;
    QQueue<Call> m_calls; // one at a time, so that touches stay in order
    QNetworkReply *m_call = nullptr;
};
