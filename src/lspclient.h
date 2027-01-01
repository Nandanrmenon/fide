#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QProcess>

#include <functional>

namespace Lsp {

QString uriFromPath(const QString &path);
// Servers may encode the same path differently, so always compare paths, not URIs.
QString pathFromUri(const QString &uri);

// Positions are (character, line), both from 0. Like Qt, LSP counts UTF-16 units.
QJsonObject toJson(QPoint position);
QPoint toPoint(const QJsonValue &position);

// Removes one complete message from the front of the buffer, if there is one.
bool takeMessage(QByteArray &buffer, QByteArray *body);

} // namespace Lsp

struct Diagnostic {
    enum Severity { Error = 1, Warning, Information, Hint };
    QPoint start;
    QPoint end;
    Severity severity = Error;
    QString message;
    QJsonObject json; // sent back when asking for fixes
};

class LspClient : public QObject
{
    Q_OBJECT

public:
    // The result is null if the request failed.
    using Callback = std::function<void(const QJsonValue &result)>;

    explicit LspClient(QObject *parent = nullptr);
    ~LspClient() override;

    // The options are the server's own.
    void start(const QStringList &command, const QString &project, const QJsonObject &options = {});
    // Shuts the server down in the background and deletes this object afterwards.
    void stop();
    bool isReady() const { return m_ready; }

    // Whether the server offers a feature, such as "hoverProvider".
    bool supports(QStringView provider) const;
    // Whether it can say beforehand what would be renamed.
    bool canPrepareRename() const;
    // The characters that make a feature start by itself.
    QString triggerCharacters(QStringView provider) const;

    // The callback is dropped if context is deleted first.
    void request(const QString &method, const QJsonObject &params, QObject *context, Callback callback);
    void notify(const QString &method, const QJsonObject &params);

    // Asks for a file's diagnostics, for servers that do not send them by themselves.
    void requestDiagnostics(const QString &path);

    // Applies an edit requested by the server; returns whether it was applied.
    std::function<bool(const QJsonObject &edit)> applyEdit;

signals:
    void ready();
    void analyzingChanged(bool analyzing);
    // Those it gave before may be wrong now.
    void hintsChanged();
    void diagnosticsPublished(const QString &path, const QList<Diagnostic> &diagnostics);
    // The server could not be started or ended by itself. Emitted once.
    void failed(const QString &reason);

private:
    struct Pending { QPointer<QObject> context; Callback callback; };

    void send(QJsonObject message);
    void read();
    void dispatch(const QJsonObject &message);
    QJsonValue answer(const QString &method, const QJsonObject &params);
    void publishDiagnostics(const QString &path, const QJsonArray &items);
    void fail(const QString &reason);

    QProcess m_process;
    QByteArray m_buffer;
    QHash<int, Pending> m_pending;
    int m_nextId = 1;
    QJsonObject m_capabilities;
    bool m_ready = false;
    bool m_stopping = false;
    bool m_failed = false;
};
