#pragma once

#include "outline.h"
#include "snippets.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTextCursor>
#include <QTimer>

#include <functional>

class CodeEditor;
class LspClient;
class PopupList;
class QHelpEvent;
class QKeyEvent;
class QLabel;

// 0: exact prefix, 1: prefix ignoring case, 2: scattered letters, -1: no match.
int completionScore(const QString &query, const QString &text);

// Keeps one editor's text in sync with the language server, and provides completion,
// signature help, hover, go to definition and code actions for it.
class Intellisense : public QObject
{
    Q_OBJECT

public:
    explicit Intellisense(CodeEditor *editor);
    ~Intellisense() override;

    void setClient(LspClient *client);

    // Tells the server that the file was written to disk.
    void saved();

    // Asks for the hints again a little later, once the user pauses.
    void updateHints() { m_hintsTimer.start(); }

    void triggerCompletion();
    void goToDefinition() { goToDefinition(-1); }
    void triggerCodeActions();
    void findReferences();
    // Calls done with what is in the file, and not at all if the server cannot tell.
    void requestSymbols(std::function<void(const QList<Symbol> &)> done);
    // Asks for the new name.
    void renameSymbol();

    bool canFormat() const;
    void format() { format({}); }
    // Formats the selection or else the file. Calls done once, also if that failed or took too long.
    void format(std::function<void()> done);

signals:
    // The server is ready for this file.
    void opened();
    // Nothing came of what the user asked for.
    void message(const QString &text);
    void referencesFound(const QString &name, const QJsonArray &locations);
    // All places of a name are to be changed.
    void renameRequested(const QJsonObject &workspaceEdit);
    void locationRequested(const QString &path, QPoint position);
    void editRequested(const QJsonObject &workspaceEdit);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    bool isReady() const;
    void leaveClient();
    void open();
    void flush();
    QJsonObject documentParams() const;
    QJsonObject positionParams(QPoint position) const;

    void update(bool manual);
    void requestCompletion(QPoint position, int startColumn, QChar trigger, int attempts = 6);
    void showCompletions();
    void completionSelected();
    void accept(QJsonObject item);
    void applyLateEdits(const QJsonArray &edits, const QTextCursor &inserted, int originalLine);
    void requestSignature(QPoint position, const QString &before);
    void requestHints();
    bool requestPlaces(QPoint position, const std::function<void(const QList<QPair<int, int>> &)> &done);
    void showHover(const QHelpEvent *event);
    void goToDefinition(int documentPosition);
    void askForName(QPoint position, const QString &name);
    QString wordAtCursor() const;
    void runCodeAction(const QJsonObject &action);
    int wordPositionAt(QPoint viewportPoint) const;

    bool handleKey(const QKeyEvent *event);
    void hidePopups();
    void showPopup(QWidget *popup, int documentPosition, bool above);

    CodeEditor *m_editor;
    const QString m_uri;
    QPointer<LspClient> m_client;
    int m_version = 0; // 0: not open on the server
    bool m_dirty = false;
    QTimer m_syncTimer;
    QTimer m_updateTimer;
    QTimer m_resolveTimer;
    QTimer m_hintsTimer;

    // Popups are children of the window, which works the same on every platform.
    QPointer<PopupList> m_completion;
    QPointer<PopupList> m_actions;
    QPointer<QLabel> m_signature;

    struct {
        QPoint start = {-1, -1};
        QList<QJsonObject> items;
        bool incomplete = false;
    } m_session;
    QHash<int, QJsonObject> m_resolved; // by index in m_session.items
    int m_completionRequest = 0;
    int m_signatureRequest = 0;
    int m_hoverRequest = 0;
    int m_actionRequest = 0;
    int m_hintsRequest = 0;
};
