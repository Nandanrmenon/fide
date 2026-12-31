#include "updates.h"

#include "settings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QVersionNumber>

namespace {

const QString kState = QStringLiteral("updates");

QJsonObject state()
{
    return Settings::pluginState()[kState].toObject();
}

void set(const QString &key, const QJsonValue &value)
{
    QJsonObject all = state();
    all[key] = value;
    Settings::setPluginState(kState, all);
}

} // namespace

Updates *Updates::instance()
{
    static QPointer<Updates> instance;
    if (!instance)
        instance = new Updates(QCoreApplication::instance());
    return instance;
}

bool Updates::isEnabled()
{
#ifdef Q_OS_WIN
    return state()[u"enabled"].toBool(true);
#else
    return state()[u"enabled"].toBool(false);
#endif
}

void Updates::setEnabled(bool on)
{
    set(QStringLiteral("enabled"), on);
    if (on)
        instance()->check();
    emit instance()->changed();
}

QString Updates::versionIn(const QByteArray &answer)
{
    static const QRegularExpression tag(QStringLiteral("^v?(\\d+(\\.\\d+){1,3})$"));
    return tag.match(QJsonDocument::fromJson(answer)[u"tag_name"].toString()).captured(1);
}

QString Updates::available()
{
    const QString latest = state()[u"latest"].toString(), own = QCoreApplication::applicationVersion();
    const bool newer = !own.isEmpty() && QVersionNumber::fromString(latest) > QVersionNumber::fromString(own);
    return isEnabled() && newer && latest != state()[u"skipped"].toString() ? latest : QString();
}

void Updates::skip(const QString &version)
{
    set(QStringLiteral("skipped"), version);
    emit instance()->changed();
}

QString Updates::page(const QString &version)
{
    return QStringLiteral("https://gitlab.com/nahnah/fide/-/releases/v") + version;
}

void Updates::check()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch(), last = state()[u"checked"].toInteger();
    if (m_busy || !isEnabled() || QCoreApplication::applicationVersion().isEmpty() || (now >= last && now - last < 24 * 60 * 60))
        return;
    m_busy = true;
    auto *network = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(QStringLiteral("https://gitlab.com/api/v4/projects/nahnah%2Ffide/releases/permalink/latest")));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
    request.setTransferTimeout(30000);
    QNetworkReply *reply = network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, network, reply] {
        m_busy = false;
        network->deleteLater(); // and the reply with it
        // Without a connection it is tried again when the next window opens.
        const QString version = reply->error() == QNetworkReply::NoError ? versionIn(reply->readAll()) : QString();
        if (version.isEmpty())
            return;
        set(QStringLiteral("checked"), QDateTime::currentSecsSinceEpoch());
        set(QStringLiteral("latest"), version);
        emit changed();
    });
}
