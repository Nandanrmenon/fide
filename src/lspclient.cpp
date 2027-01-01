#include "lspclient.h"

#include "managedservers.h"
#include "tools.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QTimer>
#include <QUrl>

namespace Lsp {

QString uriFromPath(const QString &path)
{
    return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}

QString pathFromUri(const QString &uri)
{
    QString path = QDir::cleanPath(QUrl(uri).toLocalFile());
#ifdef Q_OS_WIN
    if (path.size() > 1 && path[1] == u':')
        path[0] = path[0].toUpper();
#endif
    return path;
}

QJsonObject toJson(QPoint position)
{
    return {{QStringLiteral("line"), position.y()}, {QStringLiteral("character"), position.x()}};
}

QPoint toPoint(const QJsonValue &position)
{
    return {position[u"character"].toInt(), position[u"line"].toInt()};
}

bool takeMessage(QByteArray &buffer, QByteArray *body)
{
    for (;;) {
        const qsizetype end = buffer.indexOf("\r\n\r\n");
        if (end < 0)
            return false;
        qsizetype length = -1;
        const QList<QByteArray> headers = buffer.first(end).split('\n');
        for (const QByteArray &header : headers) {
            const qsizetype colon = header.indexOf(':');
            if (colon > 0 && header.first(colon).trimmed().compare("content-length", Qt::CaseInsensitive) == 0) {
                bool ok = false;
                length = header.mid(colon + 1).trimmed().toLongLong(&ok);
                if (!ok)
                    length = -1;
            }
        }
        const qsizetype start = end + 4;
        if (length < 0) {
            buffer.remove(0, start); // skip a header we cannot use
            continue;
        }
        if (buffer.size() - start < length)
            return false;
        *body = buffer.sliced(start, length);
        buffer.remove(0, start + length);
        return true;
    }
}

} // namespace Lsp

LspClient::LspClient(QObject *parent) : QObject(parent)
{
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &LspClient::read);
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
        qWarning("[lsp] %s", m_process.readAllStandardError().trimmed().constData());
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail(m_process.errorString());
    });
    connect(&m_process, &QProcess::finished, this, [this](int code) {
        fail(tr("The language server ended (exit code %1).").arg(code));
    });
}

LspClient::~LspClient()
{
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.closeWriteChannel();
        if (!m_process.waitForFinished(500)) {
            m_process.kill();
            m_process.waitForFinished(1000);
        }
    }
}

void LspClient::start(const QStringList &command, const QString &project, const QJsonObject &options)
{
    QProcessEnvironment environment = Tools::environment();
    const QMap<QString, QString> own = ManagedServers::environment(command.first());
    for (auto it = own.begin(); it != own.end(); ++it)
        environment.insert(it.key(), it.value());
    m_process.setProcessEnvironment(environment);
    m_process.setWorkingDirectory(project);
    m_process.start(command.first(), command.mid(1));

    const QString root = Lsp::uriFromPath(project);
    const QJsonArray markup = {QStringLiteral("markdown"), QStringLiteral("plaintext")};
    const QJsonObject completionItem = {
        {QStringLiteral("snippetSupport"), true},
        {QStringLiteral("resolveSupport"),
         QJsonObject{{QStringLiteral("properties"),
                      QJsonArray{QStringLiteral("additionalTextEdits"), QStringLiteral("documentation"),
                                 QStringLiteral("detail")}}}},
        {QStringLiteral("labelDetailsSupport"), true}};
    const QJsonArray actionKinds = {QStringLiteral("quickfix"), QStringLiteral("refactor"),
                                    QStringLiteral("refactor.extract"), QStringLiteral("refactor.inline"),
                                    QStringLiteral("refactor.rewrite"), QStringLiteral("source"),
                                    QStringLiteral("source.organizeImports"), QStringLiteral("source.fixAll")};
    const QJsonObject textDocument = {
        {QStringLiteral("synchronization"), QJsonObject{{QStringLiteral("didSave"), true}}},
        {QStringLiteral("publishDiagnostics"), QJsonObject{}},
        {QStringLiteral("definition"), QJsonObject{{QStringLiteral("linkSupport"), true}}},
        {QStringLiteral("hover"), QJsonObject{{QStringLiteral("contentFormat"), markup}}},
        {QStringLiteral("completion"), QJsonObject{{QStringLiteral("contextSupport"), true},
                                                   {QStringLiteral("completionItem"), completionItem}}},
        {QStringLiteral("signatureHelp"),
         QJsonObject{{QStringLiteral("signatureInformation"),
                      QJsonObject{{QStringLiteral("activeParameterSupport"), true},
                                  {QStringLiteral("parameterInformation"),
                                   QJsonObject{{QStringLiteral("labelOffsetSupport"), true}}}}}}},
        {QStringLiteral("documentSymbol"), QJsonObject{{QStringLiteral("hierarchicalDocumentSymbolSupport"), true}}},
        {QStringLiteral("formatting"), QJsonObject{}},
        {QStringLiteral("rangeFormatting"), QJsonObject{}},
        {QStringLiteral("references"), QJsonObject{}},
        {QStringLiteral("documentHighlight"), QJsonObject{}},
        {QStringLiteral("inlayHint"), QJsonObject{}},
        {QStringLiteral("rename"), QJsonObject{{QStringLiteral("prepareSupport"), true}}},
        {QStringLiteral("codeAction"),
         QJsonObject{{QStringLiteral("dataSupport"), true},
                     {QStringLiteral("resolveSupport"),
                      QJsonObject{{QStringLiteral("properties"), QJsonArray{QStringLiteral("edit")}}}},
                     {QStringLiteral("codeActionLiteralSupport"),
                      QJsonObject{{QStringLiteral("codeActionKind"),
                                   QJsonObject{{QStringLiteral("valueSet"), actionKinds}}}}}}}};
    QJsonObject initialization = {{QStringLiteral("suggestFromUnimportedLibraries"), true}, // Dart
                                  {QStringLiteral("provideFormatter"), true}};
    for (auto it = options.begin(); it != options.end(); ++it)
        initialization[it.key()] = it.value();
    const QJsonObject params = {
        {QStringLiteral("processId"), qint64(QCoreApplication::applicationPid())},
        {QStringLiteral("rootUri"), root},
        {QStringLiteral("workspaceFolders"),
         QJsonArray{QJsonObject{{QStringLiteral("uri"), root}, {QStringLiteral("name"), QDir(project).dirName()}}}},
        {QStringLiteral("initializationOptions"), initialization},
        {QStringLiteral("capabilities"),
         QJsonObject{{QStringLiteral("workspace"), QJsonObject{{QStringLiteral("applyEdit"), true}, {QStringLiteral("symbol"), QJsonObject{}},
                                                              {QStringLiteral("inlayHint"), QJsonObject{{QStringLiteral("refreshSupport"), true}}}}},
                     {QStringLiteral("textDocument"), textDocument}}}};
    request(QStringLiteral("initialize"), params, this, [this](const QJsonValue &result) {
        if (m_stopping)
            return;
        if (!result.isObject()) {
            fail(tr("The language server refused to start."));
            return;
        }
        m_capabilities = result[u"capabilities"].toObject();
        notify(QStringLiteral("initialized"), {});
        m_ready = true;
        emit ready();
    });
}

bool LspClient::supports(QStringView provider) const
{
    const QJsonValue value = m_capabilities[provider];
    return value.isObject() || value.toBool();
}

bool LspClient::canPrepareRename() const
{
    return m_capabilities[u"renameProvider"][u"prepareProvider"].toBool();
}

QString LspClient::triggerCharacters(QStringView provider) const
{
    QString out;
    const QJsonArray characters = m_capabilities[provider][u"triggerCharacters"].toArray();
    for (const QJsonValue &c : characters)
        out += c.toString();
    return out;
}

void LspClient::stop()
{
    if (m_stopping)
        return;
    m_stopping = true;
    m_ready = false;
    m_pending.clear();
    disconnect(this, nullptr, nullptr, nullptr); // no more signals to the outside
    if (m_process.state() == QProcess::NotRunning) {
        deleteLater();
        return;
    }
    send({{QStringLiteral("id"), m_nextId++}, {QStringLiteral("method"), QStringLiteral("shutdown")}});
    send({{QStringLiteral("method"), QStringLiteral("exit")}});
    m_process.closeWriteChannel();
    connect(&m_process, &QProcess::finished, this, &QObject::deleteLater);
    QTimer::singleShot(2000, this, [this] { m_process.kill(); });
}

void LspClient::request(const QString &method, const QJsonObject &params, QObject *context, Callback callback)
{
    const int id = m_nextId++;
    m_pending.insert(id, {context, std::move(callback)});
    send({{QStringLiteral("id"), id}, {QStringLiteral("method"), method}, {QStringLiteral("params"), params}});
}

void LspClient::notify(const QString &method, const QJsonObject &params)
{
    send({{QStringLiteral("method"), method}, {QStringLiteral("params"), params}});
}

void LspClient::send(QJsonObject message)
{
    if (m_process.state() == QProcess::NotRunning)
        return;
    message[u"jsonrpc"] = QStringLiteral("2.0");
    const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    m_process.write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
}

void LspClient::read()
{
    m_buffer += m_process.readAllStandardOutput();
    QByteArray body;
    while (Lsp::takeMessage(m_buffer, &body)) {
        const QJsonDocument message = QJsonDocument::fromJson(body);
        if (message.isObject() && !m_stopping)
            dispatch(message.object());
    }
}

void LspClient::dispatch(const QJsonObject &message)
{
    const QString method = message[u"method"].toString();
    const QJsonObject params = message[u"params"].toObject();
    if (!method.isEmpty() && message.contains(u"id")) {
        // Every request needs an answer, or the server may wait forever.
        send({{QStringLiteral("id"), message[u"id"]}, {QStringLiteral("result"), answer(method, params)}});
    } else if (method == u"textDocument/publishDiagnostics") {
        publishDiagnostics(Lsp::pathFromUri(params[u"uri"].toString()), params[u"diagnostics"].toArray());
    } else if (method == u"$/analyzerStatus") {
        emit analyzingChanged(params[u"isAnalyzing"].toBool());
    } else if (method.isEmpty()) {
        const Pending pending = m_pending.take(message[u"id"].toInt());
        if (message.contains(u"error"))
            qWarning("[lsp] %s", qPrintable(message[u"error"][u"message"].toString()));
        if (pending.context && pending.callback)
            pending.callback(message[u"result"].isUndefined() ? QJsonValue() : message[u"result"]);
    }
}

void LspClient::publishDiagnostics(const QString &path, const QJsonArray &items)
{
    QList<Diagnostic> diagnostics;
    for (const QJsonValue &item : items) {
        Diagnostic d;
        d.start = Lsp::toPoint(item[u"range"][u"start"]);
        d.end = Lsp::toPoint(item[u"range"][u"end"]);
        d.severity = Diagnostic::Severity(qBound(1, item[u"severity"].toInt(1), 4));
        d.message = item[u"message"].toString();
        d.json = item.toObject();
        diagnostics << d;
    }
    emit diagnosticsPublished(path, diagnostics);
}

void LspClient::requestDiagnostics(const QString &path)
{
    if (!m_ready || !supports(u"diagnosticProvider"))
        return;
    request(QStringLiteral("textDocument/diagnostic"),
            {{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), Lsp::uriFromPath(path)}}}}, this,
            [this, path](const QJsonValue &report) {
                if (report[u"items"].isArray())
                    publishDiagnostics(path, report[u"items"].toArray());
            });
}

QJsonValue LspClient::answer(const QString &method, const QJsonObject &params)
{
    if (method == u"workspace/applyEdit")
        return QJsonObject{{QStringLiteral("applied"), applyEdit && applyEdit(params[u"edit"].toObject())}};
    if (method == u"workspace/configuration") {
        QJsonArray result;
        for (qsizetype i = 0; i < params[u"items"].toArray().size(); ++i)
            result << QJsonValue();
        return result;
    }
    if (method == u"workspace/inlayHint/refresh")
        QTimer::singleShot(0, this, &LspClient::hintsChanged); // after the answer
    return {};
}

void LspClient::fail(const QString &reason)
{
    if (m_stopping || m_failed)
        return;
    m_failed = true;
    m_ready = false;
    m_pending.clear();
    emit failed(reason);
}
