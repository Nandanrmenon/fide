#include "accounts.h"

#include "passwordstore.h"
#include "settings.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QTimeZone>
#include <QUrlQuery>

namespace {

// Fide as it is registered there. These are public; there is no secret.
struct Service {
    const char *host;
    const char *name;
    const char *client;
    const char *scopes;
    const char *device;
    const char *token;
    const char *revoke;
    const char *api;
    const char *user; // the field with the name
};

constexpr Service kServices[] = {
    {"github.com", "GitHub", "Ov23liRkmJ4rXaP1C0lM", "repo workflow", "https://github.com/login/device/code", "https://github.com/login/oauth/access_token",
     nullptr, "https://api.github.com", "login"},
    {"gitlab.com", "GitLab", "b676414a668ca2e3edccb46753882aa88b1daff7b0f0964581df9a9e942750ed", "api write_repository",
     "https://gitlab.com/oauth/authorize_device", "https://gitlab.com/oauth/token", "https://gitlab.com/oauth/revoke", "https://gitlab.com/api/v4", "username"},
};

const QString kState = QStringLiteral("accounts");
QUrl testServer;

const Service *serviceOf(const QString &host)
{
    for (const Service &service : kServices)
        if (host == QLatin1StringView(service.host))
            return &service;
    return nullptr;
}

QUrl address(const QString &url)
{
    QUrl out(url);
    if (!testServer.isEmpty()) {
        out.setScheme(testServer.scheme());
        out.setHost(testServer.host());
        out.setPort(testServer.port());
    }
    return out;
}

QNetworkRequest requestFor(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(30000);
    // The token is for nobody else.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    return request;
}

} // namespace

Accounts::Accounts(QObject *parent) : QObject(parent), m_network(new QNetworkAccessManager(this))
{
    m_poll.setSingleShot(true);
    connect(&m_poll, &QTimer::timeout, this, &Accounts::poll);
}

Accounts *Accounts::instance()
{
    static QPointer<Accounts> instance;
    if (!instance)
        instance = new Accounts(QCoreApplication::instance());
    return instance;
}

void Accounts::setServerForTesting(const QUrl &server)
{
    testServer = server;
    PasswordStore::useMemoryForTesting();
}

bool Accounts::supports(const QString &host)
{
    return serviceOf(host);
}

QString Accounts::user(const QString &host) const
{
    return m_session.value(host, Settings::pluginState()[kState][host].toString());
}

void Accounts::setUser(const QString &host, const QString &name)
{
    QJsonObject all = Settings::pluginState()[kState].toObject();
    if (name.isEmpty())
        all.remove(host);
    else
        all[host] = name;
    Settings::setPluginState(kState, all);
}

Accounts::Token Accounts::parse(const QJsonObject &json)
{
    Token out{json[u"access_token"].toString(), json[u"refresh_token"].toString(), {}};
    if (const qint64 until = json[u"until"].toInteger())
        out.expires = QDateTime::fromSecsSinceEpoch(until, QTimeZone::UTC);
    else if (const qint64 seconds = json[u"expires_in"].toInteger())
        out.expires = QDateTime::currentDateTimeUtc().addSecs(seconds);
    return out;
}

QByteArray Accounts::save(const Token &token)
{
    QJsonObject json{{QStringLiteral("access_token"), token.access}};
    if (!token.refresh.isEmpty())
        json[u"refresh_token"] = token.refresh;
    if (token.expires.isValid())
        json[u"until"] = token.expires.toSecsSinceEpoch();
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

void Accounts::read(QNetworkReply *reply, Answer done)
{
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        reply->deleteLater();
        done(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll());
    });
}

void Accounts::post(const QUrl &url, const QUrlQuery &form, std::function<void(int, const QJsonObject &)> done)
{
    QNetworkRequest request = requestFor(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    // A plus would be read as a space.
    const QByteArray body = form.toString(QUrl::FullyEncoded).replace(u'+', QStringLiteral("%2B")).toLatin1();
    read(m_network->post(request, body), [done](int status, const QByteArray &output) { done(status, QJsonDocument::fromJson(output).object()); });
}

// ---- Signing in ----

void Accounts::signIn(const QString &host)
{
    const Service *service = serviceOf(host);
    if (!service)
        return;
    cancel();
    m_host = host;
    const int attempt = m_attempt;
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("client_id"), QLatin1StringView(service->client));
    form.addQueryItem(QStringLiteral("scope"), QLatin1StringView(service->scopes));
    post(address(QLatin1StringView(service->device)), form, [this, attempt, host](int status, const QJsonObject &json) {
        if (attempt != m_attempt)
            return;
        m_deviceCode = json[u"device_code"].toString();
        const QString code = json[u"user_code"].toString();
        const QUrl page(json[u"verification_uri"].toString());
        if (!status)
            return end(tr("There is no connection to the server."));
        if (m_deviceCode.isEmpty() || code.isEmpty() || page.scheme() != u"https" || page.host() != host)
            return end(json[u"error_description"].toString(tr("The server did not give a code.")));
        m_until = QDateTime::currentDateTimeUtc().addSecs(json[u"expires_in"].toInteger(300));
        m_poll.setInterval(qBound(1, json[u"interval"].toInt(5), 60) * (testServer.isEmpty() ? 1000 : 10));
        m_poll.start();
        emit codeReady(host, code, page);
    });
}

void Accounts::cancel()
{
    ++m_attempt;
    m_poll.stop();
    m_host.clear();
    m_deviceCode.clear();
}

void Accounts::end(const QString &error, const QString &note)
{
    const QString host = m_host;
    cancel();
    emit finished(host, error, note);
}

void Accounts::poll()
{
    const Service *service = serviceOf(m_host);
    if (!service)
        return;
    if (QDateTime::currentDateTimeUtc() > m_until)
        return end(tr("The code was not entered in time."));
    const int attempt = m_attempt;
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("client_id"), QLatin1StringView(service->client));
    form.addQueryItem(QStringLiteral("device_code"), m_deviceCode);
    form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("urn:ietf:params:oauth:grant-type:device_code"));
    post(address(QLatin1StringView(service->token)), form, [this, attempt](int status, const QJsonObject &json) {
        if (attempt != m_attempt)
            return;
        const QString error = json[u"error"].toString();
        if (const Token token = parse(json); !token.access.isEmpty())
            return accept(m_host, token);
        if (error == u"slow_down")
            m_poll.setInterval(m_poll.interval() + (testServer.isEmpty() ? 5000 : 10));
        else if (error == u"access_denied")
            return end(tr("It was not allowed on the website."));
        else if (error == u"expired_token")
            return end(tr("The code was not entered in time."));
        else if (!error.isEmpty() && error != u"authorization_pending")
            return end(json[u"error_description"].toString(error));
        else if (error.isEmpty() && status && status < 500) // what is this?
            return end(tr("The server gave an answer that Fide does not understand."));
        m_poll.start(); // the user is not done yet, or the connection is gone for a moment
    });
}

void Accounts::accept(const QString &host, const Token &token)
{
    const Service *service = serviceOf(host);
    const int attempt = m_attempt;
    QNetworkRequest request = requestFor(address(QLatin1StringView(service->api) + QStringLiteral("/user")));
    request.setRawHeader("Authorization", "Bearer " + token.access.toUtf8());
    read(m_network->get(request), [this, host, token, service, attempt](int status, const QByteArray &output) {
        if (attempt != m_attempt)
            return;
        const QString name = QJsonDocument::fromJson(output)[QLatin1StringView(service->user)].toString();
        if (status != 200 || name.isEmpty())
            return end(tr("The server did not say whose account it is."));
        PasswordStore::write(host, QString::fromUtf8(save(token)), [this, host, token, name, attempt](bool ok) {
            if (attempt != m_attempt) {
                if (ok)
                    PasswordStore::remove(host); // it was cancelled meanwhile
                return;
            }
            m_tokens[host] = token;
            if (ok)
                setUser(host, name);
            else
                m_session[host] = name;
            end({}, ok ? QString() : tr("The system has no open password store, so you stay signed in only until you close Fide."));
            emit changed(host);
        });
    });
}

void Accounts::signOut(const QString &host)
{
    const Service *service = serviceOf(host);
    if (!service)
        return;
    if (service->revoke)
        token(host, [this, service](const QString &token) {
            if (token.isEmpty())
                return;
            QUrlQuery form;
            form.addQueryItem(QStringLiteral("client_id"), QLatin1StringView(service->client));
            form.addQueryItem(QStringLiteral("token"), token);
            post(address(QLatin1StringView(service->revoke)), form, [](int, const QJsonObject &) {});
        });
    m_tokens.remove(host);
    m_session.remove(host);
    setUser(host, {});
    PasswordStore::remove(host);
    emit changed(host);
}

// ---- Using it ----

void Accounts::token(const QString &host, std::function<void(const QString &)> done)
{
    if (user(host).isEmpty())
        return done({});
    if (m_tokens.value(host).isGood())
        return done(m_tokens.value(host).access);
    // All who ask meanwhile get the same answer: a second refresh would not be valid.
    m_waiting[host] << std::move(done);
    if (m_waiting[host].size() > 1)
        return;
    if (m_session.contains(host))
        return refresh(host, m_tokens.value(host));
    // Another window of Fide may have a newer one already.
    PasswordStore::read(host, [this, host](const QString &secret) {
        const Token token = parse(QJsonDocument::fromJson(secret.toUtf8()).object());
        if (token.isGood()) {
            m_tokens[host] = token;
            return answer(host, token.access);
        }
        refresh(host, token);
    });
}

void Accounts::answer(const QString &host, const QString &token)
{
    for (const Waiting &done : m_waiting.take(host))
        done(token);
}

void Accounts::refresh(const QString &host, const Token &old)
{
    if (old.refresh.isEmpty())
        return answer(host, {});
    const Service *service = serviceOf(host);
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("client_id"), QLatin1StringView(service->client));
    form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("refresh_token"));
    form.addQueryItem(QStringLiteral("refresh_token"), old.refresh);
    post(address(QLatin1StringView(service->token)), form, [this, host](int, const QJsonObject &json) {
        const Token token = parse(json);
        if (user(host).isEmpty())
            return answer(host, {}); // signed out meanwhile
        if (!token.access.isEmpty()) {
            m_tokens[host] = token;
            if (!m_session.contains(host))
                PasswordStore::write(host, QString::fromUtf8(save(token)), [](bool) {});
        }
        answer(host, token.access);
    });
}

void Accounts::ask(const QString &host, const QString &path, Answer done, const QByteArray &accept, const QByteArray &body)
{
    token(host, [this, host, path, done, accept, body](const QString &token) {
        const Service *service = serviceOf(host);
        if (token.isEmpty() || !service)
            return done(401, {});
        QNetworkRequest request = requestFor(address(QLatin1StringView(service->api) + path));
        request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
        request.setRawHeader("Accept", accept);
        if (body.isEmpty())
            return read(m_network->get(request), done);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        read(m_network->post(request, body), done);
    });
}

QStringList Accounts::gitArguments(const QString &host)
{
    // The empty one turns off the others, which would keep a copy of the token.
    const QString key = QStringLiteral("credential.https://%1.helper=").arg(host);
    return {QStringLiteral("-c"), QStringLiteral("credential.helper="), QStringLiteral("-c"), key, QStringLiteral("-c"),
            key + QStringLiteral("!f() { test \"$1\" = get && printf 'username=oauth2\\npassword=%s\\n' \"$FIDE_TOKEN\"; }; f")};
}
