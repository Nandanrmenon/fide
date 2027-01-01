#include "emulatorpanel.h"

#include "icons.h"
#include "tools.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTcpServer>
#include <QToolBar>

namespace {

QHash<QString, int> startedByFide; // id and console port, 0 until it is known

void askToStop(int console)
{
    const QString adb = Tools::find(QStringLiteral("adb"));
    if (console && !adb.isEmpty())
        QProcess::startDetached(adb, {QStringLiteral("-s"), QStringLiteral("emulator-%1").arg(console),
                                      QStringLiteral("emu"), QStringLiteral("kill")});
}

} // namespace

// The device's screen, scaled to fit. Passes on the mouse as a finger, and the keyboard.
class EmulatorScreen : public QWidget
{
public:
    explicit EmulatorScreen(EmulatorClient *client) : m_client(client)
    {
        setObjectName(QStringLiteral("emulatorScreen"));
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_OpaquePaintEvent);
        m_resized.setSingleShot(true);
        m_resized.setInterval(200);
        connect(&m_resized, &QTimer::timeout, this, &EmulatorScreen::startStream);
        m_wheelEnd.setSingleShot(true);
        m_wheelEnd.setInterval(120);
        connect(&m_wheelEnd, &QTimer::timeout, this, [this] { endWheel(); });
        connect(client, &EmulatorClient::frame, this, [this](const QImage &image, int turns) {
            m_image = image;
            m_turns = turns;
            update();
        });
    }

    void setDevice(const QSize &screen)
    {
        m_device = screen;
        m_image = {};
        startStream();
        update();
    }
    void startStream()
    {
        if (isVisible())
            m_client->stream(size() * devicePixelRatio());
    }

    // From widget coordinates to pixels in the natural orientation.
    static QPoint toDevice(QPointF point, const QRectF &shown, int turns, const QSize &device)
    {
        const qreal x = qBound(0.0, (point.x() - shown.x()) / shown.width(), 1.0);
        const qreal y = qBound(0.0, (point.y() - shown.y()) / shown.height(), 1.0);
        const QPointF natural = EmulatorClient::unrotated({x, y}, turns);
        return {qMin(int(natural.x() * device.width()), device.width() - 1),
                qMin(int(natural.y() * device.height()), device.height() - 1)};
    }

protected:
    QRectF shown() const
    {
        const QSizeF size = QSizeF(m_image.size()).scaled(this->size(), Qt::KeepAspectRatio);
        return {(width() - size.width()) / 2, (height() - size.height()) / 2, size.width(), size.height()};
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Window));
        if (m_image.isNull())
            return;
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(shown(), m_image);
    }
    void resizeEvent(QResizeEvent *) override { m_resized.start(); }
    void showEvent(QShowEvent *) override { m_resized.start(); }

    void send(QPointF point, EmulatorClient::Touch phase)
    {
        if (!m_image.isNull() && !m_device.isEmpty())
            m_client->touch(toDevice(point, shown(), m_turns, m_device), phase);
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::RightButton)
            m_client->key(QStringLiteral("GoBack"));
        if (event->button() != Qt::LeftButton || !shown().contains(event->position()))
            return;
        endWheel();
        m_pressed = true;
        send(event->position(), EmulatorClient::Press);
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_pressed)
            send(event->position(), EmulatorClient::Move);
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && std::exchange(m_pressed, false))
            send(event->position(), EmulatorClient::Release);
    }

    // Phones have no wheel, so it drags a finger.
    void wheelEvent(QWheelEvent *event) override
    {
        if (m_pressed || m_image.isNull())
            return;
        if (!m_wheelEnd.isActive()) {
            m_wheel = event->position();
            send(m_wheel, EmulatorClient::Press);
        }
        m_wheel += QPointF(event->angleDelta()) * height() / 1200.0;
        m_wheel = {qBound(shown().left(), m_wheel.x(), shown().right()), qBound(shown().top(), m_wheel.y(), shown().bottom())};
        send(m_wheel, EmulatorClient::Move);
        m_wheelEnd.start();
        event->accept();
    }
    void endWheel()
    {
        if (!m_wheel.isNull())
            send(m_wheel, EmulatorClient::Release);
        m_wheel = {};
        m_wheelEnd.stop();
    }

    bool event(QEvent *event) override
    {
        // Typed text belongs to the device, not to Fide's shortcuts, and Tab does not leave it.
        if (event->type() == QEvent::ShortcutOverride) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if (!(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && !isFunctionKey(key->key()))
                event->accept();
        } else if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Tab) {
            m_client->type(QStringLiteral("\t"));
            return true;
        }
        return QWidget::event(event);
    }
    static bool isFunctionKey(int key) { return key >= Qt::Key_F1 && key <= Qt::Key_F35; }
    void keyPressEvent(QKeyEvent *event) override
    {
        static const QHash<int, QString> names = {
            {Qt::Key_Return, QStringLiteral("Enter")}, {Qt::Key_Enter, QStringLiteral("Enter")},
            {Qt::Key_Backspace, QStringLiteral("Backspace")}, {Qt::Key_Delete, QStringLiteral("Delete")},
            {Qt::Key_Left, QStringLiteral("ArrowLeft")}, {Qt::Key_Right, QStringLiteral("ArrowRight")},
            {Qt::Key_Up, QStringLiteral("ArrowUp")}, {Qt::Key_Down, QStringLiteral("ArrowDown")},
            {Qt::Key_Home, QStringLiteral("Home")}, {Qt::Key_End, QStringLiteral("End")},
            {Qt::Key_Escape, QStringLiteral("GoBack")}, {Qt::Key_VolumeUp, QStringLiteral("AudioVolumeUp")},
            {Qt::Key_VolumeDown, QStringLiteral("AudioVolumeDown")}};
        const QString text = event->text();
        if (const QString name = names.value(event->key()); !name.isEmpty())
            m_client->key(name);
        else if (!text.isEmpty() && text[0].isPrint() && !(event->modifiers() & Qt::ControlModifier))
            m_client->type(text);
        else
            QWidget::keyPressEvent(event);
    }

private:
    EmulatorClient *m_client;
    QImage m_image;
    QSize m_device;
    int m_turns = 0;
    bool m_pressed = false;
    QPointF m_wheel;
    QTimer m_wheelEnd;
    QTimer m_resized;
};

EmulatorPanel::EmulatorPanel(QWidget *parent)
    : QWidget(parent), m_devices(new QComboBox), m_start(new QPushButton(tr("Start"))), m_buttons(new QToolBar),
      m_pages(new QStackedWidget), m_message(new QLabel), m_screen(new EmulatorScreen(&m_client))
{
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_message->setMargin(24);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_pages->addWidget(m_message);
    m_pages->addWidget(m_screen);
    const auto button = [this](Icons::Shape icon, const QString &text, auto slot) {
        m_buttons->addAction(Icons::get(icon), text, this, slot);
    };
    button(Icons::Back, tr("Back"), [this] { m_client.key(QStringLiteral("GoBack")); });
    button(Icons::Home, tr("Home"), [this] { m_client.key(QStringLiteral("GoHome")); });
    button(Icons::Overview, tr("Recent Apps"), [this] { m_client.key(QStringLiteral("AppSwitch")); });
    button(Icons::Rotate, tr("Rotate"), [this] { m_client.rotate(++m_turns); });
    button(Icons::Power, tr("Shut Down"), [this] { stop(); });
    m_devices->setObjectName(QStringLiteral("emulators"));

    auto *top = new QHBoxLayout;
    top->setContentsMargins(6, 4, 6, 4);
    top->addWidget(m_devices, 1);
    top->addWidget(m_start);
    m_buttons->setIconSize({16, 16});
    top->addWidget(m_buttons);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(top);
    layout->addWidget(m_pages, 1);
    setMinimumWidth(240);

    connect(m_start, &QPushButton::clicked, this, [this] { open(current().id); });
    connect(m_devices, &QComboBox::activated, this, [this] {
        m_client.disconnect();
        look();
    });
    connect(&m_client, &EmulatorClient::lost, this, [this](const QString &reason) {
        setMessage(tr("The connection to the emulator ended.\n\n%1").arg(reason));
        updateActions();
    });
    connect(&m_client, &EmulatorClient::frame, this, [this] { m_pages->setCurrentWidget(m_screen); });
    m_looking.setInterval(1000);
    connect(&m_looking, &QTimer::timeout, this, &EmulatorPanel::look);
    m_alive.setInterval(60000);
    connect(&m_alive, &QTimer::timeout, &m_client, &EmulatorClient::keepAlive);
    m_alive.start();
    look();
}

Emulator EmulatorPanel::current() const
{
    return m_known.value(m_devices->currentIndex());
}

void EmulatorPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    m_looking.start();
    look();
}

void EmulatorPanel::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    m_looking.stop();
}

void EmulatorPanel::setMessage(const QString &text)
{
    m_message->setText(text);
    m_pages->setCurrentWidget(m_message);
}

void EmulatorPanel::updateActions()
{
    m_buttons->setVisible(m_client.isConnected());
    m_start->setVisible(!m_client.isConnected());
    m_start->setEnabled(!m_known.isEmpty() && m_starting.isEmpty() && !current().console);
}

void EmulatorPanel::look()
{
    const QString chosen = current().id;
    const QList<Emulator> found = Emulator::all();
    for (const Emulator &emulator : found)
        if (startedByFide.contains(emulator.id) && emulator.console)
            startedByFide[emulator.id] = emulator.console;
    const auto ids = [](const QList<Emulator> &list) {
        QStringList out;
        for (const Emulator &emulator : list)
            out << emulator.id;
        return out;
    };
    if (ids(found) != ids(m_known)) {
        m_devices->clear();
        for (const Emulator &emulator : found)
            m_devices->addItem(emulator.name, emulator.id);
        m_devices->setCurrentIndex(qMax(0, m_devices->findData(chosen)));
    }
    m_known = found;

    if (!m_client.isConnected()) {
        const Emulator emulator = current();
        if (emulator.port && !emulator.token.isEmpty()) {
            m_starting.clear();
            m_turns = 0;
            m_client.connectTo(emulator);
            setMessage(tr("Connecting…"));
            m_screen->setDevice(emulator.screen);
            m_pages->setCurrentWidget(m_screen); // it needs a size before it can ask for frames
        } else if (m_known.isEmpty()) {
            setMessage(tr("There are no virtual devices. Create one with Android Studio's Device Manager."));
        } else if (emulator.console) {
            setMessage(tr("%1 is running in a window of its own. Close it, then start it here.").arg(emulator.name));
        } else if (!m_starting.isEmpty()) {
            if (m_startTime.hasExpired(60000)) {
                startedByFide.remove(m_starting);
                m_starting.clear();
                QFile log(m_log);
                const QString text = log.open(QIODevice::ReadOnly) ? QString::fromUtf8(log.readAll()).trimmed() : QString();
                setMessage(tr("The emulator did not start.\n\n%1").arg(text.right(800)));
            }
        } else if (m_message->text().isEmpty()) {
            setMessage(tr("Start a virtual device to show it here."));
        }
    }
    updateActions();
}

bool EmulatorPanel::open(const QString &id)
{
    look();
    const int index = m_devices->findData(id);
    if (index < 0)
        return false;
    if (index != m_devices->currentIndex()) {
        m_client.disconnect();
        m_devices->setCurrentIndex(index);
        look();
    }
    if (!current().console && m_starting.isEmpty())
        start(current());
    return true;
}

void EmulatorPanel::start(const Emulator &emulator)
{
    const QString program = Tools::find(QStringLiteral("emulator"));
    if (program.isEmpty()) {
        setMessage(tr("The Android emulator was not found. Install it with Android Studio, or choose its folder in "
                      "Preferences > Programs."));
        return;
    }
    QTcpServer probe; // finds a free port
    probe.listen(QHostAddress::LocalHost);
    const int port = probe.serverPort();
    probe.close();

    const QDir cache(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/fide"));
    cache.mkpath(QStringLiteral("."));
    m_log = cache.filePath(QStringLiteral("emulator.log"));
    QProcess process;
    process.setProgram(program);
    // The token keeps other users and programs out. Without anybody watching, as after a crash of
    // Fide, the emulator ends by itself.
    process.setArguments({QStringLiteral("-avd"), emulator.id, QStringLiteral("-no-window"), QStringLiteral("-grpc"),
                          QString::number(port), QStringLiteral("-grpc-use-token"), QStringLiteral("-idle-grpc-timeout"),
                          QStringLiteral("300")});
    QProcessEnvironment environment = Tools::environment();
    // It saves its state when it shuts down, and by default gets only 20 seconds for that.
    environment.insert(QStringLiteral("ANDROID_EMULATOR_WAIT_TIME_BEFORE_KILL"), QStringLiteral("90"));
    process.setProcessEnvironment(environment);
    process.setStandardOutputFile(m_log);
    process.setStandardErrorFile(m_log, QIODevice::Append);
    if (!process.startDetached()) {
        setMessage(tr("The emulator could not be started: %1").arg(process.errorString()));
        return;
    }
    m_starting = emulator.id;
    m_startTime.start();
    startedByFide[emulator.id] = 0;
    setMessage(tr("Starting %1…").arg(emulator.name));
    updateActions();
}

void EmulatorPanel::stop()
{
    const Emulator emulator = current();
    m_client.disconnect();
    askToStop(emulator.console);
    startedByFide.remove(emulator.id);
    setMessage(tr("%1 is shutting down.").arg(emulator.name));
    m_looking.stop(); // it still counts as running for a while
    QTimer::singleShot(8000, this, [this] {
        m_message->clear();
        if (isVisible())
            m_looking.start();
        look();
    });
    updateActions();
}

void EmulatorPanel::stopStarted()
{
    const QList<Emulator> running = Emulator::all();
    for (const Emulator &emulator : running)
        if (startedByFide.contains(emulator.id))
            askToStop(emulator.console);
    startedByFide.clear();
}
