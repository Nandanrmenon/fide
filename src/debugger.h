#pragma once

#include "languages.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPoint>
#include <QSet>
#include <QTimer>

#include <functional>

class DapClient;
class QProcess;

struct Breakpoint {
    int line = 0; // from 0
    bool enabled = true;
    QString condition; // stops only if it is true
    QString log; // prints this instead of stopping, with {expressions} filled in

    bool operator==(const Breakpoint &) const = default;
};

struct StackFrame {
    int id = 0;
    QString name;
    QString path; // empty if there is no such file
    QPoint position;
};

struct DebugThread {
    int id = 0;
    QString name;
};

struct DebugVariable {
    QString name;
    QString value;
    QString type;
    int reference = 0; // asks for what is in it, if it is not 0
    int container = 0; // the reference it came from
};

// Runs a program in a debugger. Which one, and how to start it, comes from the plugins.
class Debugger : public QObject
{
    Q_OBJECT

public:
    enum State { Idle, Starting, Running, Paused };

    explicit Debugger(QObject *parent = nullptr);
    ~Debugger() override;

    // The plugin's debugger for a language, or one with an empty key.
    static ServerInfo forLanguage(const QString &language);
    static ServerInfo find(const QString &key);

    // Launch is the configuration for the debugger, with everything filled in. The arguments are for
    // the debugger's own command.
    void start(const ServerInfo &debugger, const QJsonObject &launch, const QString &folder, const QStringList &arguments = {});
    void stop();
    // Ends everything at once, when the window closes.
    void kill();

    State state() const { return m_state; }
    bool isActive() const { return m_state != Idle; }
    void resume();
    void pause();
    void stepOver() { step(QStringLiteral("next")); }
    void stepInto() { step(QStringLiteral("stepIn")); }
    void stepOut() { step(QStringLiteral("stepOut")); }
    void runTo(const QString &path, int line);
    // A request that only some debuggers know, such as hotReload.
    void custom(const QString &request);

    const QMap<QString, QList<Breakpoint>> &breakpoints() const { return m_breakpoints; }
    void setBreakpoints(const QString &path, const QList<Breakpoint> &breakpoints);
    // The breakpoints and the chosen kinds of errors, to keep them with the project.
    QJsonObject save() const;
    void restore(const QJsonObject &json);
    // Whether the debugger found a place for it. True if nobody knows.
    bool isVerified(const QString &path, int line) const { return !m_unverified.contains({path, line}); }

    // Kinds of errors to stop at, as the debugger offers them: id, name and whether it is on.
    struct ExceptionFilter { QString id; QString name; bool on; };
    const QList<ExceptionFilter> &exceptionFilters() const { return m_filters; }
    void setExceptionFilter(const QString &id, bool on);

    // What is known while it is paused.
    const QList<DebugThread> &threads() const { return m_threads; }
    int thread() const { return m_thread; }
    void selectThread(int id);
    const QList<StackFrame> &frames() const { return m_frames; }
    int frame() const { return m_frame; }
    void selectFrame(int index);
    QString reason() const { return m_reason; }

    using Variables = std::function<void(const QList<DebugVariable> &)>;
    // The groups of variables of the current frame, such as Locals. The type is what the protocol calls
    // the presentation hint: locals, arguments or registers.
    void scopes(Variables done);
    void variables(int reference, Variables done);
    // The value has no name. Not ok: it is an error message.
    void evaluate(const QString &expression, const QString &context, std::function<void(bool ok, const DebugVariable &value)> done);
    void setVariable(const DebugVariable &variable, const QString &value, std::function<void(bool ok, const QString &text)> done);

signals:
    void stateChanged();
    void output(const QString &text);
    // It paused, or another thread or frame was chosen.
    void frameChanged();
    void breakpointsChanged(const QString &path);
    void filtersChanged();
    void adapterEvent(const QString &name);

private:
    struct Session {
        DapClient *client = nullptr;
        QJsonObject capabilities;
        QJsonObject launch;
        QString request; // launch or attach
        bool initialized = false;
    };

    void tryNext();
    void open(DapClient *client, const QJsonObject &launch, const QString &request);
    void handleEvent(Session *session, const QString &name, const QJsonObject &body);
    void handleRequest(Session *session, const QJsonObject &request);
    void configure(Session *session);
    void sendBreakpoints(Session *session, const QString &path, const std::function<void()> &done = {});
    void sendFilters(Session *session, DapClient *client, const std::function<void()> &done);
    void stopped(Session *session, const QJsonObject &body);
    void readFrames();
    void step(const QString &request);
    void running();
    void sessionEnded(Session *session);
    void end(const QString &message = {});
    void setState(State state);
    bool handles(const QString &path) const;

    State m_state = Idle;
    ServerInfo m_info;
    QList<QStringList> m_commands; // still to be tried
    QJsonObject m_launch;
    QString m_folder;
    QProcess *m_process = nullptr;
    QString m_errors; // what the debugger itself printed
    quint16 m_port = 0; // 0: it talks over its process
    qint64 m_program = 0; // the process that is debugged, if the debugger tells
    bool m_answered = false;
    bool m_stopping = false;
    QTimer m_killTimer;
    QList<Session *> m_sessions; // the first one starts the others
    Session *m_active = nullptr; // which paused last

    QMap<QString, QList<Breakpoint>> m_breakpoints;
    QSet<QPair<QString, int>> m_unverified;
    QHash<QPair<Session *, int>, QPair<QString, int>> m_ids; // which breakpoint a debugger is talking about
    QPair<QString, int> m_runTo = {QString(), -1};
    QList<ExceptionFilter> m_filters;
    QHash<QString, bool> m_chosenFilters;

    QList<DebugThread> m_threads;
    QList<StackFrame> m_frames;
    int m_thread = 0;
    int m_frame = -1;
    int m_pause = 0; // answers of an earlier one are ignored
    QString m_reason;
};
