#include "debugger.h"

#include "dapclient.h"
#include "lspclient.h"
#include "managedservers.h"
#include "processrunner.h"
#include "projectfiles.h"
#include "tools.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTcpServer>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <unistd.h>
#endif

namespace {

QJsonObject threadArguments(int thread)
{
    return {{QStringLiteral("threadId"), thread}};
}

DebugVariable variableFrom(const QJsonValue &json, int container)
{
    return {json[u"name"].toString(), json[u"value"].toString(), json[u"type"].toString(), json[u"variablesReference"].toInt(), container};
}

// A debugger may start the program in a group of its own, where killAll() does not reach it.
void killProgram(qint64 id)
{
#ifdef Q_OS_UNIX
    if (id > 1)
        ::kill(::getpgid(pid_t(id)) == pid_t(id) ? -pid_t(id) : pid_t(id), SIGKILL);
#else
    if (id > 0)
        QProcess::execute(QStringLiteral("taskkill"), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"), QString::number(id)});
#endif
}

void killAll(QProcess *process)
{
#ifdef Q_OS_UNIX
    if (process->processId() > 0)
        ::kill(-pid_t(process->processId()), SIGKILL); // it has a group of its own
#else
    if (process->processId() > 0)
        QProcess::execute(QStringLiteral("taskkill"), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"),
                                                       QString::number(process->processId())});
#endif
    process->kill();
}

} // namespace

Debugger::Debugger(QObject *parent) : QObject(parent)
{
    m_killTimer.setSingleShot(true);
    connect(&m_killTimer, &QTimer::timeout, this, [this] { end(); });
}

Debugger::~Debugger()
{
    blockSignals(true);
    kill();
}

ServerInfo Debugger::find(const QString &key)
{
    for (const ServerInfo &info : Languages::servers())
        if (info.isDebugger && info.key == key)
            return info;
    return {};
}

ServerInfo Debugger::forLanguage(const QString &language)
{
    for (const ServerInfo &info : Languages::servers())
        if (info.isDebugger && info.data[u"languages"].toArray().contains(language))
            return info;
    return {};
}

// ---- Start and end ----

void Debugger::start(const ServerInfo &debugger, const QJsonObject &launch, const QString &folder, const QStringList &arguments)
{
    if (isActive())
        return;
    m_info = debugger;
    m_launch = launch;
    if (!m_launch.contains(u"request"))
        m_launch[u"request"] = QStringLiteral("launch");
    m_folder = folder;
    m_commands = Languages::serverCommands(debugger.key);
    for (QStringList &command : m_commands)
        command += arguments;
    m_filters.clear();
    m_unverified.clear();
    m_runTo = {QString(), -1};
    m_stopping = false;
    m_answered = false;
    m_errors.clear();
    if (m_commands.isEmpty()) {
        emit output(tr("%1 is not installed. %2\n").arg(debugger.name, ManagedServers::available(debugger)
                                                           ? tr("Preferences > Languages can install it.") : debugger.installHint));
        return;
    }
    setState(Starting);
    tryNext();
}

void Debugger::tryNext()
{
    QStringList command = m_commands.takeFirst();
    m_port = 0;
    if (command.join(u' ').contains(QStringLiteral("${port}"))) {
        QTcpServer server; // finds one that is free
        if (server.listen(QHostAddress::LocalHost))
            m_port = server.serverPort();
        server.close();
        command.replaceInStrings(QStringLiteral("${port}"), QString::number(m_port));
    }
    auto *process = new QProcess(this);
    m_process = process;
#ifdef Q_OS_UNIX
    process->setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
    QProcessEnvironment environment = Tools::environment();
    const QMap<QString, QString> own = ManagedServers::environment(command.first());
    for (auto it = own.begin(); it != own.end(); ++it)
        environment.insert(it.key(), it.value());
    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(m_folder);
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
        m_errors = (m_errors + QString::fromUtf8(process->readAllStandardError())).right(4000);
    });
    const auto gone = [this, process] {
        if (process != m_process)
            return;
        // An old version may not know the protocol. Then the next one is worth a try.
        if (!m_answered && !m_stopping && !m_commands.isEmpty()) {
            for (Session *session : std::as_const(m_sessions))
                session->client->deleteLater();
            qDeleteAll(m_sessions);
            m_sessions.clear();
            process->deleteLater();
            tryNext();
            return;
        }
        end(m_answered || m_stopping ? QString() : tr("%1 did not start.\n%2").arg(m_info.name, m_errors));
    };
    connect(process, &QProcess::finished, this, gone);
    connect(process, &QProcess::errorOccurred, this, [this, process, gone](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || process != m_process)
            return;
        m_errors = process->errorString() + u'\n';
        gone();
    });
    process->start(command.first(), command.mid(1));
    if (process != m_process)
        return; // it already failed
    if (m_port)
        connect(process, &QProcess::readyReadStandardOutput, process, [process] { process->readAllStandardOutput(); });
    open(m_port ? new DapClient(m_port, this) : new DapClient(process, this), m_launch, m_launch[u"request"].toString());
}

void Debugger::open(DapClient *client, const QJsonObject &launch, const QString &request)
{
    auto *session = new Session{client, {}, launch, request, false};
    m_sessions << session;
    // Sessions are only deleted along with their client, or after disconnecting it.
    connect(client, &DapClient::eventReceived, this, [this, session](const QString &name, const QJsonObject &body) { handleEvent(session, name, body); });
    connect(client, &DapClient::requested, this, [this, session](const QJsonObject &request) { handleRequest(session, request); });
    connect(client, &DapClient::closed, this, [this, session] { sessionEnded(session); }, Qt::QueuedConnection);
    connect(client, &DapClient::opened, this, [this, session] {
        const QJsonObject arguments = {{QStringLiteral("clientID"), QStringLiteral("fide")},
                                       {QStringLiteral("clientName"), QStringLiteral("Fide")},
                                       {QStringLiteral("adapterID"), std::as_const(session->launch)[u"type"].toString(m_info.key)},
                                       {QStringLiteral("linesStartAt1"), true},
                                       {QStringLiteral("columnsStartAt1"), true},
                                       {QStringLiteral("pathFormat"), QStringLiteral("path")},
                                       {QStringLiteral("supportsVariableType"), true},
                                       {QStringLiteral("supportsStartDebuggingRequest"), true}};
        session->client->request(QStringLiteral("initialize"), arguments, [this, session](bool ok, const QJsonObject &body, const QString &message) {
            if (!ok)
                return end(tr("%1 did not start: %2\n").arg(m_info.name, message));
            m_answered = true;
            session->capabilities = body;
            if (session == m_sessions.first()) {
                m_filters.clear();
                for (const QJsonValue &filter : body[u"exceptionBreakpointFilters"].toArray()) {
                    const QString id = filter[u"filter"].toString();
                    m_filters << ExceptionFilter{id, filter[u"label"].toString(id), m_chosenFilters.value(id, filter[u"default"].toBool())};
                }
                emit filtersChanged();
            }
            session->client->request(session->request, session->launch, [this, session](bool ok, const QJsonObject &, const QString &message) {
                if (!ok && !m_stopping && session == m_sessions.value(0))
                    end(tr("The program could not be started: %1\n").arg(message));
                else if (ok && m_state == Starting)
                    setState(Running);
            });
        });
    });
}

void Debugger::configure(Session *session)
{
    if (session->initialized)
        return;
    session->initialized = true;
    for (auto it = m_breakpoints.cbegin(); it != m_breakpoints.cend(); ++it)
        sendBreakpoints(session, it.key());
    const auto done = [this, session] {
        if (m_sessions.contains(session) && session->capabilities[u"supportsConfigurationDoneRequest"].toBool())
            session->client->request(QStringLiteral("configurationDone"), {});
        if (m_state == Starting)
            setState(Running);
    };
    if (m_filters.isEmpty())
        done();
    else
        sendFilters(session, session->client, done);
}

void Debugger::handleRequest(Session *session, const QJsonObject &request)
{
    // The one for JavaScript has a session for each process, on the same port.
    if (request[u"command"].toString() == u"startDebugging" && m_port) {
        const QJsonValue arguments = request[u"arguments"];
        session->client->respond(request, true);
        open(new DapClient(m_port, this), arguments[u"configuration"].toObject(), arguments[u"request"].toString());
        return;
    }
    session->client->respond(request, false);
}

void Debugger::stop()
{
    if (!isActive() || m_stopping)
        return;
    m_stopping = true;
    if (!m_answered)
        return end();
    // Not gone after a moment: it is ended the hard way.
    m_killTimer.start(3000);
    for (qsizetype i = m_sessions.size() - 1; i >= 0; --i) {
        const bool first = i == 0;
        m_sessions[i]->client->request(QStringLiteral("disconnect"), {{QStringLiteral("terminateDebuggee"), true}},
                                       [this, first](bool, const QJsonObject &, const QString &) {
                                           if (first)
                                               QTimer::singleShot(0, this, [this] { end(); });
                                       });
    }
}

void Debugger::kill()
{
    if (!isActive())
        return;
    m_stopping = true;
    // The debugger knows best what it started.
    if (m_answered && m_process) {
        for (qsizetype i = m_sessions.size() - 1; i >= 0; --i) {
            DapClient *client = m_sessions[i]->client;
            client->disconnect(this);
            client->request(QStringLiteral("disconnect"), {{QStringLiteral("terminateDebuggee"), true}});
            client->flush();
        }
        m_process->disconnect(this);
        m_process->waitForFinished(700);
    }
    end();
}

void Debugger::sessionEnded(Session *session)
{
    if (!m_sessions.contains(session))
        return;
    if (session == m_sessions.first() || m_sessions.size() == 2) {
        // The rest has nothing to do any more.
        stop();
        return;
    }
    m_sessions.removeOne(session);
    DapClient *client = session->client;
    client->disconnect(this);
    // Its program waits until the debugger let go of it.
    client->request(QStringLiteral("disconnect"), {}, [client](bool, const QJsonObject &, const QString &) { client->deleteLater(); });
    connect(client, &DapClient::closed, client, &QObject::deleteLater);
    if (m_active == session) {
        m_active = nullptr;
        running();
    }
    delete session;
}

void Debugger::end(const QString &message)
{
    m_killTimer.stop();
    if (!message.isEmpty())
        emit output(message);
    m_active = nullptr;
    ++m_pause;
    for (Session *session : std::as_const(m_sessions)) {
        session->client->disconnect(this);
        session->client->deleteLater();
    }
    qDeleteAll(m_sessions);
    m_sessions.clear();
    if (QProcess *process = std::exchange(m_process, nullptr)) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            killAll(process);
            process->waitForFinished(1000);
        }
        process->deleteLater();
    }
    killProgram(std::exchange(m_program, 0));
    m_frames.clear();
    m_threads.clear();
    m_frame = -1;
    m_reason.clear();
    m_unverified.clear();
    m_ids.clear();
    setState(Idle);
}

void Debugger::setState(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged();
}

// ---- Events ----

void Debugger::handleEvent(Session *session, const QString &name, const QJsonObject &body)
{
    if (name == u"initialized") {
        configure(session);
    } else if (name == u"stopped") {
        stopped(session, body);
    } else if (name == u"continued") {
        if (session == m_active)
            running();
    } else if (name == u"output") {
        // Others are important ones for the user, which are in the text anyway, or statistics.
        const QString category = body[u"category"].toString(QStringLiteral("console"));
        if (category != u"telemetry")
            emit output(ProcessRunner::clean(body[u"output"].toString()));
    } else if (name == u"process") {
        if (body[u"isLocalProcess"].toBool(true))
            m_program = body[u"systemProcessId"].toInteger();
    } else if (name == u"exited") {
        m_program = 0; // the number may soon belong to another one
        emit output(tr("\nFinished with exit code %1.\n").arg(body[u"exitCode"].toInt()));
    } else if (name == u"terminated") {
        sessionEnded(session);
    } else if (name == u"breakpoint") {
        const QJsonValue changed = body[u"breakpoint"];
        const QPair<QString, int> place = m_ids.value({session, changed[u"id"].toInt(-1)});
        if (changed[u"verified"].toBool() && m_unverified.remove(place))
            emit breakpointsChanged(place.first);
    } else {
        emit adapterEvent(name);
    }
}

void Debugger::stopped(Session *session, const QJsonObject &body)
{
    m_active = session;
    m_thread = body[u"threadId"].toInt(m_thread);
    const QString text = body[u"text"].toString(), description = body[u"description"].toString();
    m_reason = !text.isEmpty() && !description.isEmpty() && text != description ? description + QStringLiteral(": ") + text
        : !description.isEmpty() ? description : !text.isEmpty() ? text : body[u"reason"].toString();
    if (m_runTo.second >= 0) {
        const QString path = std::exchange(m_runTo, {QString(), -1}).first;
        for (Session *s : std::as_const(m_sessions))
            sendBreakpoints(s, path);
    }
    const int pause = ++m_pause;
    m_active->client->request(QStringLiteral("threads"), {}, [this, pause](bool, const QJsonObject &answer, const QString &) {
        if (pause != m_pause)
            return;
        m_threads.clear();
        for (const QJsonValue &thread : answer[u"threads"].toArray())
            m_threads << DebugThread{thread[u"id"].toInt(), thread[u"name"].toString()};
        if (!m_threads.isEmpty() && std::none_of(m_threads.cbegin(), m_threads.cend(), [this](const DebugThread &t) { return t.id == m_thread; }))
            m_thread = m_threads.first().id;
        readFrames();
    });
}

void Debugger::readFrames()
{
    const int pause = m_pause;
    QJsonObject arguments = threadArguments(m_thread);
    arguments[u"startFrame"] = 0;
    arguments[u"levels"] = 100;
    m_active->client->request(QStringLiteral("stackTrace"), arguments, [this, pause](bool, const QJsonObject &body, const QString &) {
        if (pause != m_pause)
            return;
        m_frames.clear();
        for (const QJsonValue &frame : body[u"stackFrames"].toArray()) {
            QString path = QDir::fromNativeSeparators(frame[u"source"][u"path"].toString());
            if (path.startsWith(u"file://"))
                path = Lsp::pathFromUri(path);
            if (!QFileInfo(path).isFile())
                path.clear();
            m_frames << StackFrame{frame[u"id"].toInt(), frame[u"name"].toString(), pathInProject(QDir::cleanPath(path), m_folder),
                                   {qMax(0, frame[u"column"].toInt() - 1), qMax(0, frame[u"line"].toInt() - 1)}};
        }
        // Code of the project is what the user wants to see, if an error is raised deep in a library.
        m_frame = 0;
        for (int i = 0; i < m_frames.size(); ++i) {
            if (!m_frames[i].path.isEmpty()) {
                m_frame = i;
                break;
            }
        }
        m_state = Paused;
        emit stateChanged();
        emit frameChanged();
    });
}

void Debugger::running()
{
    ++m_pause;
    m_frames.clear();
    m_threads.clear();
    m_frame = -1;
    m_reason.clear();
    if (m_state == Paused)
        setState(Running);
}

// ---- Commands ----

void Debugger::resume()
{
    step(QStringLiteral("continue"));
}

void Debugger::step(const QString &request)
{
    if (m_state != Paused || !m_active)
        return;
    DapClient *client = m_active->client;
    const int thread = m_thread;
    running();
    client->request(request, threadArguments(thread), [this](bool ok, const QJsonObject &, const QString &message) {
        if (!ok && !m_stopping)
            emit output(message + u'\n');
    });
}

void Debugger::pause()
{
    if (m_state != Running || m_sessions.isEmpty())
        return;
    // In JavaScript the last session is the program.
    DapClient *client = m_sessions.last()->client;
    client->request(QStringLiteral("threads"), {}, [this, client = QPointer<DapClient>(client)](bool, const QJsonObject &body, const QString &) {
        if (!client || m_state != Running)
            return;
        const int thread = body[u"threads"].toArray().at(0)[u"id"].toInt(m_thread);
        client->request(QStringLiteral("pause"), threadArguments(thread), [this](bool ok, const QJsonObject &, const QString &message) {
            if (!ok && !m_stopping)
                emit output(message + u'\n');
        });
    });
}

void Debugger::runTo(const QString &path, int line)
{
    if (m_state != Paused || !m_active)
        return;
    m_runTo = {path, line};
    // It must not go on before the line is known.
    const auto waiting = std::make_shared<qsizetype>(m_sessions.size());
    const QPointer<DapClient> client(m_active->client);
    const int thread = m_thread;
    running();
    for (Session *session : std::as_const(m_sessions))
        sendBreakpoints(session, path, [client, thread, waiting] {
            if (--*waiting == 0 && client)
                client->request(QStringLiteral("continue"), threadArguments(thread));
        });
}

void Debugger::custom(const QString &request)
{
    if (isActive() && !m_sessions.isEmpty())
        m_sessions.first()->client->request(request, {});
}

// ---- Breakpoints ----

bool Debugger::handles(const QString &path) const
{
    return m_info.data[u"languages"].toArray().contains(Languages::forFile(path)->id);
}

void Debugger::setBreakpoints(const QString &path, const QList<Breakpoint> &breakpoints)
{
    if (m_breakpoints.value(path) == breakpoints)
        return;
    if (breakpoints.isEmpty())
        m_breakpoints.remove(path);
    else
        m_breakpoints[path] = breakpoints;
    for (Session *session : std::as_const(m_sessions))
        if (session->initialized)
            sendBreakpoints(session, path);
    emit breakpointsChanged(path);
}

QJsonObject Debugger::save() const
{
    QJsonObject files, filters;
    for (auto it = m_breakpoints.cbegin(); it != m_breakpoints.cend(); ++it) {
        QJsonArray list;
        for (const Breakpoint &breakpoint : it.value())
            list << QJsonObject{{QStringLiteral("line"), breakpoint.line}, {QStringLiteral("enabled"), breakpoint.enabled},
                                {QStringLiteral("condition"), breakpoint.condition}, {QStringLiteral("log"), breakpoint.log}};
        files[it.key()] = list;
    }
    for (auto it = m_chosenFilters.cbegin(); it != m_chosenFilters.cend(); ++it)
        filters[it.key()] = it.value();
    return {{QStringLiteral("breakpoints"), files}, {QStringLiteral("errors"), filters}};
}

void Debugger::restore(const QJsonObject &json)
{
    QStringList paths = m_breakpoints.keys();
    m_breakpoints.clear();
    m_chosenFilters.clear();
    m_filters.clear();
    const QJsonObject files = json[u"breakpoints"].toObject(), filters = json[u"errors"].toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        QList<Breakpoint> list;
        for (const QJsonValue &b : it->toArray())
            list << Breakpoint{b[u"line"].toInt(), b[u"enabled"].toBool(true), b[u"condition"].toString(), b[u"log"].toString()};
        if (list.isEmpty() || !QFileInfo::exists(it.key()))
            continue;
        m_breakpoints[it.key()] = list;
        paths << it.key();
    }
    for (auto it = filters.begin(); it != filters.end(); ++it)
        m_chosenFilters[it.key()] = it->toBool();
    paths.removeDuplicates();
    for (const QString &path : std::as_const(paths))
        emit breakpointsChanged(path);
}

void Debugger::sendBreakpoints(Session *session, const QString &path, const std::function<void()> &done)
{
    if (!handles(path)) {
        if (done)
            done();
        return;
    }
    QJsonArray list;
    QList<int> lines;
    for (const Breakpoint &breakpoint : m_breakpoints.value(path)) {
        if (!breakpoint.enabled)
            continue;
        QJsonObject json = {{QStringLiteral("line"), breakpoint.line + 1}};
        if (!breakpoint.condition.isEmpty())
            json[u"condition"] = breakpoint.condition;
        if (!breakpoint.log.isEmpty())
            json[u"logMessage"] = breakpoint.log;
        list << json;
        lines << breakpoint.line;
    }
    if (m_runTo.first == path && m_runTo.second >= 0 && !lines.contains(m_runTo.second))
        list << QJsonObject{{QStringLiteral("line"), m_runTo.second + 1}};
    const QJsonObject source = {{QStringLiteral("path"), QDir::toNativeSeparators(path)}, {QStringLiteral("name"), QFileInfo(path).fileName()}};
    session->client->request(QStringLiteral("setBreakpoints"), {{QStringLiteral("source"), source}, {QStringLiteral("breakpoints"), list}},
                             [this, session, path, lines, done](bool ok, const QJsonObject &body, const QString &) {
                                 m_unverified.removeIf([&](const QPair<QString, int> &b) { return b.first == path; });
                                 const QJsonArray results = body[u"breakpoints"].toArray();
                                 for (qsizetype i = 0; i < lines.size(); ++i) {
                                     if (results[i][u"id"].isDouble())
                                         m_ids[{session, results[i][u"id"].toInt()}] = {path, lines[i]};
                                     if (!ok || !results[i][u"verified"].toBool())
                                         m_unverified << QPair(path, lines[i]);
                                 }
                                 emit breakpointsChanged(path);
                                 if (done)
                                     done();
                             });
}

void Debugger::sendFilters(Session *, DapClient *client, const std::function<void()> &done)
{
    QJsonArray on;
    for (const ExceptionFilter &filter : std::as_const(m_filters))
        if (filter.on)
            on << filter.id;
    client->request(QStringLiteral("setExceptionBreakpoints"), {{QStringLiteral("filters"), on}},
                    [done](bool, const QJsonObject &, const QString &) {
                        if (done)
                            done();
                    });
}

void Debugger::setExceptionFilter(const QString &id, bool on)
{
    m_chosenFilters[id] = on;
    for (ExceptionFilter &filter : m_filters)
        if (filter.id == id)
            filter.on = on;
    for (Session *session : std::as_const(m_sessions))
        if (session->initialized)
            sendFilters(session, session->client, {});
}

// ---- Looking at the program ----

void Debugger::selectThread(int id)
{
    if (m_state != Paused || !m_active || id == m_thread)
        return;
    m_thread = id;
    ++m_pause;
    readFrames();
}

void Debugger::selectFrame(int index)
{
    if (m_state != Paused || index < 0 || index >= m_frames.size())
        return;
    m_frame = index;
    emit frameChanged();
}

void Debugger::scopes(Variables done)
{
    if (m_state != Paused || !m_active || m_frame < 0 || m_frame >= m_frames.size())
        return;
    const int pause = m_pause;
    m_active->client->request(QStringLiteral("scopes"), {{QStringLiteral("frameId"), m_frames[m_frame].id}},
                              [this, pause, done](bool, const QJsonObject &body, const QString &) {
                                  if (pause != m_pause)
                                      return;
                                  QList<DebugVariable> out;
                                  for (const QJsonValue &scope : body[u"scopes"].toArray()) {
                                      DebugVariable variable = variableFrom(scope, 0);
                                      variable.type = scope[u"presentationHint"].toString();
                                      out << variable;
                                  }
                                  done(out);
                              });
}

void Debugger::variables(int reference, Variables done)
{
    if (m_state != Paused || !m_active)
        return;
    const int pause = m_pause;
    m_active->client->request(QStringLiteral("variables"), {{QStringLiteral("variablesReference"), reference}},
                              [this, pause, reference, done](bool, const QJsonObject &body, const QString &) {
                                  if (pause != m_pause)
                                      return;
                                  constexpr qsizetype most = 1000;
                                  QList<DebugVariable> out;
                                  for (const QJsonValue &variable : body[u"variables"].toArray()) {
                                      out << variableFrom(variable, reference);
                                      if (out.size() == most) {
                                          out << DebugVariable{QStringLiteral("…"), {}, {}, 0, 0};
                                          break;
                                      }
                                  }
                                  done(out);
                              });
}

void Debugger::evaluate(const QString &expression, const QString &context, std::function<void(bool, const DebugVariable &)> done)
{
    if (m_state != Paused || !m_active)
        return;
    QJsonObject arguments = {{QStringLiteral("expression"), expression}, {QStringLiteral("context"), context}};
    if (m_frame >= 0 && m_frame < m_frames.size())
        arguments[u"frameId"] = m_frames[m_frame].id;
    const int pause = m_pause;
    m_active->client->request(QStringLiteral("evaluate"), arguments, [this, pause, expression, done](bool ok, const QJsonObject &body, const QString &message) {
        if (pause == m_pause)
            done(ok, {expression, ok ? body[u"result"].toString() : message, body[u"type"].toString(), body[u"variablesReference"].toInt(), 0});
    });
}

void Debugger::setVariable(const DebugVariable &variable, const QString &value, std::function<void(bool, const QString &)> done)
{
    if (m_state != Paused || !m_active || !variable.container)
        return;
    m_active->client->request(QStringLiteral("setVariable"),
                              {{QStringLiteral("variablesReference"), variable.container}, {QStringLiteral("name"), variable.name},
                               {QStringLiteral("value"), value}},
                              [done](bool ok, const QJsonObject &body, const QString &message) { done(ok, ok ? body[u"value"].toString() : message); });
}
