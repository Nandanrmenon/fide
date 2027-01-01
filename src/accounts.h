#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QUrlQuery;

// The user's accounts on GitHub and GitLab. They sign in on the website, where they enter a code
// that Fide shows, so Fide never sees their password. What it gets instead is in PasswordStore.
class Accounts : public QObject
{
    Q_OBJECT

public:
    static Accounts *instance();
    // Whether Fide is known there; other servers would need it to be registered too.
    static bool supports(const QString &host);

    // The name of the account; empty if nobody is signed in.
    QString user(const QString &host) const;
    // Answers with codeReady, and in the end with finished. Only one at a time.
    void signIn(const QString &host);
    void cancel();
    void signOut(const QString &host);

    // Empty if that is not possible now.
    void token(const QString &host, std::function<void(const QString &token)> done);
    using Answer = std::function<void(int status, const QByteArray &output)>; // the status is 0 without a connection
    // Asks the service as the user. The path is that of its API. With a body it is sent as JSON.
    void ask(const QString &host, const QString &path, Answer done, const QByteArray &accept = "application/json", const QByteArray &body = {});

    // Makes git use the token in the variable FIDE_TOKEN for that server, and nothing else.
    static QStringList gitArguments(const QString &host);

    // All servers are that one then.
    static void setServerForTesting(const QUrl &server);

signals:
    void codeReady(const QString &host, const QString &code, const QUrl &page);
    // The error is empty if it worked. The note is for the user either way.
    void finished(const QString &host, const QString &error, const QString &note);
    void changed(const QString &host);

private:
    struct Token {
        QString access;
        QString refresh;
        QDateTime expires; // invalid if it does not
        bool isGood() const { return !access.isEmpty() && (!expires.isValid() || expires > QDateTime::currentDateTimeUtc().addSecs(60)); }
    };
    using Waiting = std::function<void(const QString &)>;

    explicit Accounts(QObject *parent);
    static Token parse(const QJsonObject &json);
    static QByteArray save(const Token &token);
    void post(const QUrl &url, const QUrlQuery &form, std::function<void(int status, const QJsonObject &)> done);
    void read(QNetworkReply *reply, Answer done);
    void poll();
    void end(const QString &error, const QString &note = {});
    void accept(const QString &host, const Token &token);
    void refresh(const QString &host, const Token &old);
    void answer(const QString &host, const QString &token);
    void setUser(const QString &host, const QString &name);

    QNetworkAccessManager *m_network;
    QHash<QString, Token> m_tokens;
    QHash<QString, QString> m_session; // names of those the system could not keep
    QHash<QString, QList<Waiting>> m_waiting;
    // The one that is signing in.
    QString m_host;
    QString m_deviceCode;
    QDateTime m_until;
    QTimer m_poll;
    int m_attempt = 0;
};
