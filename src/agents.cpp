#include "agents.h"

#include "settings.h"
#include "tools.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>

namespace {

const QString kState = QStringLiteral("agents");

QJsonObject state()
{
    return Settings::pluginState()[kState].toObject();
}

void setInState(const QString &key, const QString &id, bool on)
{
    QJsonObject all = state(), one = all[key].toObject();
    if (on)
        one[id] = true;
    else
        one.remove(id);
    all[key] = one;
    Settings::setPluginState(kState, all);
}

// Used until the registry was read, which has newer versions.
QList<Agent> builtIn()
{
    return {
        // Anthropic does not allow other programs to use the subscriptions of its users. The
        // argument makes the agent refuse them, so that only keys and Console accounts work.
        {QStringLiteral("claude-acp"), QStringLiteral("Claude"), Agents::tr("By Anthropic, with an API key"), QStringLiteral("@agentclientprotocol/claude-agent-acp@0.120.1"),
         {QStringLiteral("--hide-claude-auth")}, {}, {}, QStringLiteral("ANTHROPIC_API_KEY"), {}, QUrl(QStringLiteral("https://platform.claude.com/settings/keys"))},
        {QStringLiteral("github-copilot-cli"), QStringLiteral("GitHub Copilot"), Agents::tr("By GitHub, with your GitHub account"), QStringLiteral("@github/copilot@1.0.129"),
         {QStringLiteral("--acp")}, {}, QStringLiteral("copilot"), {}, {}, {}},
        {QStringLiteral("codex-acp"), QStringLiteral("Codex"), Agents::tr("By OpenAI, with ChatGPT or an API key"), QStringLiteral("@agentclientprotocol/codex-acp@2.18.0"),
         {}, {}, {}, QStringLiteral("OPENAI_API_KEY"), QStringLiteral("api-key"), QUrl(QStringLiteral("https://platform.openai.com/api-keys"))},
        {QStringLiteral("gemini"), QStringLiteral("Gemini"), Agents::tr("By Google, with an account or an API key"), QStringLiteral("@google/gemini-cli@0.74.1"),
         {QStringLiteral("--acp")}, {}, QStringLiteral("gemini"), QStringLiteral("GEMINI_API_KEY"), QStringLiteral("gemini-api-key"), QUrl(QStringLiteral("https://aistudio.google.com/apikey"))},
        {QStringLiteral("opencode"), QStringLiteral("OpenCode"), Agents::tr("Open source, for many providers and local models"), QStringLiteral("opencode-ai@2.7.0"),
         {QStringLiteral("acp")}, {}, QStringLiteral("opencode"), {}, {}, {}},
    };
}

QString registryFile()
{
    return Settings::dataDir() + QStringLiteral("/agents.json");
}

} // namespace

QStringList Agent::command() const
{
    if (!program.isEmpty())
        if (const QString path = Tools::find(program); !path.isEmpty())
            return QStringList{path} + arguments;
    const QString npx = Tools::find(QStringLiteral("npx"));
    return npx.isEmpty() ? QStringList() : QStringList{npx, QStringLiteral("--yes"), package} + arguments;
}

bool Agent::isInstalled() const
{
    return !program.isEmpty() && !Tools::find(program).isEmpty();
}

Agents::Agents(QObject *parent) : QObject(parent), m_network(new QNetworkAccessManager(this)) {}

Agents *Agents::instance()
{
    static QPointer<Agents> instance;
    if (!instance)
        instance = new Agents(QCoreApplication::instance());
    return instance;
}

qsizetype Agents::known()
{
    return builtIn().size();
}

QList<Agent> Agents::parse(const QByteArray &registry)
{
    // It becomes an argument of npx, so it has to be a package and nothing else.
    static const QRegularExpression valid(QStringLiteral("^(@[a-z0-9][\\w.-]*/)?[a-z0-9][\\w.-]*@[0-9][\\w.+-]*$"));
    QList<Agent> out;
    for (const QJsonValue &value : QJsonDocument::fromJson(registry)[u"agents"].toArray()) {
        const QJsonValue npx = value[u"distribution"][u"npx"];
        Agent agent;
        agent.id = value[u"id"].toString();
        agent.name = value[u"name"].toString();
        agent.description = value[u"description"].toString();
        agent.package = npx[u"package"].toString();
        for (const QJsonValue &argument : npx[u"args"].toArray())
            agent.arguments << argument.toString();
        const QJsonObject variables = npx[u"env"].toObject();
        for (auto it = variables.begin(); it != variables.end(); ++it)
            agent.variables[it.key()] = it.value().toString();
        if (!agent.id.isEmpty() && !agent.name.isEmpty() && valid.match(agent.package).hasMatch())
            out << agent;
    }
    return out;
}

QList<Agent> Agents::all() const
{
    QList<Agent> out = builtIn();
    QFile file(registryFile());
    if (!file.open(QIODevice::ReadOnly))
        return out;
    const qsizetype known = out.size();
    for (const Agent &agent : parse(file.readAll())) {
        const auto same = std::find_if(out.begin(), out.begin() + known, [&](const Agent &one) { return one.id == agent.id; });
        if (same == out.begin() + known)
            out << agent;
        else if (same->package.section(u'@', 0, -2) == agent.package.section(u'@', 0, -2))
            same->package = agent.package; // the newer version, started as Fide does it
    }
    std::sort(out.begin() + known, out.end(), [](const Agent &a, const Agent &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return out;
}

std::optional<Agent> Agents::find(const QString &id) const
{
    for (const Agent &agent : all())
        if (agent.id == id)
            return agent;
    return {};
}

void Agents::update()
{
    if (const QFileInfo file(registryFile()); file.exists() && file.lastModified().daysTo(QDateTime::currentDateTime()) < 1)
        return;
    QNetworkRequest request(QUrl(QStringLiteral("https://cdn.agentclientprotocol.com/registry/v1/latest/registry.json")));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
    request.setTransferTimeout(20000);
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QByteArray answer = reply->readAll();
        if (reply->error() != QNetworkReply::NoError || parse(answer).isEmpty())
            return;
        QDir().mkpath(Settings::dataDir());
        QSaveFile file(registryFile());
        if (file.open(QIODevice::WriteOnly) && file.write(answer) == answer.size() && file.commit())
            emit changed();
    });
}

QString Agents::current()
{
    return state()[u"current"].toString();
}

void Agents::setCurrent(const QString &id)
{
    QJsonObject all = state();
    all[u"current"] = id;
    Settings::setPluginState(kState, all);
}

bool Agents::isAccepted(const QString &id)
{
    return state()[u"accepted"][id].toBool();
}

void Agents::accept(const QString &id)
{
    setInState(QStringLiteral("accepted"), id, true);
}

bool Agents::hasKey(const QString &id)
{
    return state()[u"keys"][id].toBool();
}

void Agents::setHasKey(const QString &id, bool has)
{
    setInState(QStringLiteral("keys"), id, has);
}
