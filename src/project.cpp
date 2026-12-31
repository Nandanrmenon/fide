#include "project.h"

#include "plugins.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace {

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(1'000'000) : QByteArray();
}

QStringList strings(const QJsonValue &value)
{
    return value.isString() ? QStringList{value.toString()}
                            : QVariant(value.toArray().toVariantList()).toStringList();
}

bool exists(const QDir &dir, const QString &pattern)
{
    if (!pattern.contains(u'*'))
        return dir.exists(pattern);
    const QFileInfo info(dir.filePath(pattern));
    return !QDir(info.path()).entryList({info.fileName()}, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
}

QString replaced(QString text, const Variables &variables)
{
    for (auto it = variables.begin(); it != variables.end(); ++it)
        text.replace(QStringLiteral("${%1}").arg(it.key()), it.value().join(u' '));
    return text;
}

// For ${cores}. A compiler can take 2 GB, and a computer that runs out of memory stops responding.
int parallelJobs()
{
    int jobs = QThread::idealThreadCount();
#ifdef Q_OS_UNIX
    const qint64 memory = qint64(sysconf(_SC_PHYS_PAGES)) * sysconf(_SC_PAGESIZE);
    if (memory > 0)
        jobs = qMin(jobs, int((memory + (1 << 30)) / (qint64(2) << 30)));
#endif
    return qMax(1, jobs);
}

// The items an "each" entry stands for: files, folders, keys of a JSON object or matching lines.
QStringList itemsOf(const QJsonObject &each, const QDir &dir)
{
    QStringList items;
    for (const QString &file : strings(each[u"files"]))
        if (dir.exists(file))
            items << file;
    if (const QString folder = each[u"folders"].toString(); !folder.isEmpty())
        items << QDir(dir.filePath(folder)).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &file : strings(each[u"file"])) {
        const QByteArray content = read(dir.filePath(file));
        if (const QString keys = each[u"keys"].toString(); !keys.isEmpty())
            items << QJsonDocument::fromJson(content)[keys].toObject().keys();
        if (const QString line = each[u"lines"].toString(); !line.isEmpty()) {
            const QRegularExpression pattern(line, QRegularExpression::MultilineOption);
            for (auto it = pattern.globalMatch(QString::fromUtf8(content)); it.hasNext();)
                items << it.next().captured(1);
        }
    }
    items.removeDuplicates();
    if (const QString matching = each[u"matching"].toString(); !matching.isEmpty())
        items = items.filter(QRegularExpression(matching));
    if (const QString excluding = each[u"excluding"].toString(); !excluding.isEmpty())
        items.removeIf([pattern = QRegularExpression(excluding)](const QString &item) { return pattern.match(item).hasMatch(); });
    items.removeAll(QString());
    return items.mid(0, 50);
}

void addCommands(const QJsonArray &entries, const QString &root, const QString &group, const Variables &variables,
                 QList<Command> &out)
{
    const QDir dir(root);
    for (const QJsonValue &value : entries) {
        const QJsonObject entry = value.toObject();
        const QString line = entry[u"command"].toString().trimmed();
        if (line.isEmpty() || !Project::matches(entry[u"when"], root))
            continue;
        const auto add = [&](const Variables &all) {
            Command command = Command::parse(replaced(entry[u"name"].toString(line), all), line,
                                             QDir::cleanPath(dir.filePath(replaced(entry[u"folder"].toString(), all))))
                                  .with(all);
            command.group = group;
            command.details = entry;
            for (const QString &key : {QStringLiteral("before"), QStringLiteral("debug")})
                if (entry.contains(key))
                    command.details[key] = fillIn(entry[key], all);
            if (!command.program.isEmpty())
                out << command;
        };
        if (!entry.contains(u"each")) {
            add(variables);
            continue;
        }
        for (const QString &item : itemsOf(entry[u"each"].toObject(), dir)) {
            Variables all = variables;
            all[QStringLiteral("item")] = {item};
            add(all);
        }
    }
}

} // namespace

QJsonValue fillIn(const QJsonValue &json, const Variables &variables)
{
    if (json.isString())
        return replaced(json.toString(), variables);
    if (json.isArray()) {
        QJsonArray out;
        for (const QJsonValue &value : json.toArray()) {
            const QString text = value.toString();
            const bool alone = text.startsWith(u"${") && text.indexOf(u'}') == text.size() - 1;
            const auto it = alone ? variables.constFind(text.sliced(2).chopped(1)) : variables.constEnd();
            if (it == variables.constEnd())
                out << fillIn(value, variables);
            else
                for (const QString &one : *it)
                    out << one;
        }
        return out;
    }
    if (json.isObject()) {
        QJsonObject out = json.toObject();
        for (auto it = out.begin(); it != out.end(); ++it)
            *it = fillIn(*it, variables);
        return out;
    }
    return json;
}

Command Command::parse(const QString &name, const QString &line, const QString &folder)
{
    QStringList parts = QProcess::splitCommand(line);
    const QString program = parts.isEmpty() ? QString() : parts.takeFirst();
    return {name, program, parts, folder, {}, {}};
}

Command Command::with(const Variables &variables) const
{
    Command out = *this;
    out.program = replaced(program, variables);
    out.arguments.clear();
    for (const QString &argument : arguments) {
        const bool alone = argument.startsWith(u"${") && argument.indexOf(u'}') == argument.size() - 1;
        const auto it = alone ? variables.constFind(argument.sliced(2).chopped(1)) : variables.constEnd();
        if (it != variables.constEnd())
            out.arguments << *it;
        else
            out.arguments << replaced(argument, variables);
    }
    return out;
}

QString Command::text() const
{
    QStringList parts = {program};
    for (const QString &argument : arguments)
        parts << (argument.contains(u' ') || argument.isEmpty() ? u'"' + argument + u'"' : argument);
    return parts.join(u' ');
}

bool Project::matches(const QJsonValue &when, const QString &folder)
{
    if (when.isArray()) { // any of them
        for (const QJsonValue &option : when.toArray())
            if (matches(option, folder))
                return true;
        return false;
    }
    const QJsonObject condition = when.toObject();
    const QDir dir(folder);
    if (condition.contains(u"os")) {
#if defined(Q_OS_WIN)
        const QString os = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
        const QString os = QStringLiteral("macos");
#else
        const QString os = QStringLiteral("linux");
#endif
        if (!strings(condition[u"os"]).contains(os))
            return false;
    }
    if (condition.contains(u"plugin") && !Plugins::isInstalled(condition[u"plugin"].toString()))
        return false;
    if (condition.contains(u"files")) {
        const QStringList files = strings(condition[u"files"]);
        if (std::none_of(files.begin(), files.end(), [&](const QString &file) { return exists(dir, file); }))
            return false;
    }
    if (const QJsonObject contains = condition[u"contains"].toObject(); !contains.isEmpty()) {
        const QRegularExpression pattern(contains[u"pattern"].toString());
        const QStringList files = strings(contains[u"files"]);
        if (std::none_of(files.begin(), files.end(), [&](const QString &file) {
                return dir.exists(file) && pattern.match(QString::fromUtf8(read(dir.filePath(file)))).hasMatch();
            }))
            return false;
    }
    if (const QJsonObject key = condition[u"jsonKey"].toObject(); !key.isEmpty()) {
        const QJsonDocument document = QJsonDocument::fromJson(read(dir.filePath(key[u"file"].toString())));
        const QStringList sections = strings(key[u"in"]);
        if (std::none_of(sections.begin(), sections.end(), [&](const QString &section) {
                return document[section].toObject().contains(key[u"key"].toString());
            }))
            return false;
    }
    return !condition.contains(u"not") || !matches(condition[u"not"], folder);
}

Project Project::detect(const QString &root)
{
    Project project;
    project.root = root;
    const QJsonObject own = QJsonDocument::fromJson(read(commandsFile(root))).object();
    addCommands(own[u"run"].toArray(), root, QStringLiteral("Custom"), {}, project.runs);
    addCommands(own[u"tasks"].toArray(), root, QStringLiteral("Custom"), {}, project.tasks);

    for (const QJsonObject &rule : Plugins::entries(QStringLiteral("projects"))) {
        if (!matches(rule[u"when"], root))
            continue;
        const QString name = rule[u"name"].toString();
        project.kinds << name;
        if (const QString server = rule[u"startServer"].toString(); !server.isEmpty() && !project.servers.contains(server))
            project.servers << server;
        Variables variables = {{QStringLiteral("cores"), {QString::number(parallelJobs())}}};
        const QJsonObject definitions = rule[u"variables"].toObject();
        for (auto it = definitions.begin(); it != definitions.end(); ++it) {
            for (const QJsonValue &option : it.value().toArray()) { // the first that fits
                if (!matches(option[u"when"], root))
                    continue;
                const QString value = option[u"from"].isObject() ? itemsOf(option[u"from"].toObject(), QDir(root)).value(0)
                                                                 : option[u"value"].toString();
                if (value.isEmpty())
                    continue;
                variables[it.key()] = {value};
                break;
            }
        }
        addCommands(rule[u"run"].toArray(), root, name, variables, project.runs);
        addCommands(rule[u"tasks"].toArray(), root, name, variables, project.tasks);
    }
    return project;
}

QString Project::commandsFile(const QString &root)
{
    return QDir(root).filePath(QStringLiteral(".fide.json"));
}

QByteArray Project::commandsTemplate()
{
    return R"({
  "run": [
    { "name": "Example", "command": "echo Hello from Fide", "folder": "." }
  ],
  "tasks": [
    { "name": "Example Task", "command": "echo Done" }
  ]
}
)";
}
