#include "devices.h"

#include "project.h"
#include "tools.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

QList<Device> Devices::parseDevices(const QJsonObject &source, const QByteArray &output)
{
    if (source.contains(u"pattern")) {
        QList<Device> out;
        const QRegularExpression pattern(source[u"pattern"].toString(), QRegularExpression::MultilineOption);
        for (auto it = pattern.globalMatch(QString::fromUtf8(output)); it.hasNext();) {
            const auto m = it.next();
            const QString id = m.captured(u"id"), name = m.captured(u"name");
            out << Device{id, name.isEmpty() ? id : QString(name).replace(u'_', u' '), !m.captured(u"emulator").isEmpty(), false};
        }
        return out;
    }
    // The program may print notices, such as an available upgrade, around the JSON.
    const qsizetype start = output.startsWith('[') ? 0 : output.indexOf("\n[") + 1;
    const qsizetype end = output.lastIndexOf(']');
    const QJsonArray devices = QJsonDocument::fromJson(output.sliced(start, qMax<qsizetype>(0, end + 1 - start))).array();
    QList<Device> out;
    for (const QJsonValue &d : devices) {
        const QString id = d[source[u"id"].toString()].toString();
        if (!id.isEmpty() && d[source[u"supported"].toString()].toBool(true))
            out << Device{id, d[source[u"name"].toString()].toString(id), d[source[u"emulator"].toString()].toBool(), false};
    }
    return out;
}

QList<Device> Devices::parseEmulators(const QJsonObject &source, const QByteArray &output)
{
    QList<Device> out;
    const QRegularExpression pattern(source[u"emulatorPattern"].toString(), QRegularExpression::MultilineOption);
    for (auto it = pattern.globalMatch(QString::fromUtf8(output)); it.hasNext();) {
        const auto m = it.next();
        if (!m.captured(u"id").isEmpty())
            out << Device{m.captured(u"id"), m.captured(u"name"), true, true};
    }
    return out;
}

void Devices::run(const QString &line, std::function<void(const QByteArray &)> callback)
{
    QStringList parts = QProcess::splitCommand(line);
    const QString program = parts.isEmpty() ? QString() : Tools::find(parts.takeFirst(), m_folder);
    if (program.isEmpty()) {
        callback({});
        return;
    }
    auto *process = new QProcess(this);
    process->setProcessEnvironment(Tools::environment());
    process->setWorkingDirectory(m_folder);
    connect(process, &QProcess::finished, this, [process, callback] {
        process->deleteLater();
        callback(process->readAllStandardOutput());
    });
    connect(process, &QProcess::errorOccurred, this, [process, callback](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            callback({});
        }
    });
    QTimer::singleShot(60000, process, &QProcess::kill);
    process->start(program, parts);
    process->closeWriteChannel();
}

void Devices::setSource(const QJsonObject &source, const QString &folder)
{
    if (source == m_source && folder == m_folder)
        return;
    m_source = source;
    m_folder = folder;
    m_devices.clear();
    emit changed();
    refresh();
}

void Devices::refresh()
{
    const int request = ++m_request;
    if (m_source.isEmpty())
        return;
    // One after the other: some tools, like Flutter, only run one command at a time anyway.
    run(m_source[u"list"].toString(), [this, request](const QByteArray &output) {
        if (request != m_request)
            return;
        m_devices = parseDevices(m_source, output);
        for (const QJsonValue &extra : m_source[u"extra"].toArray())
            if (Project::matches(extra[u"when"], m_folder))
                m_devices << Device{extra[u"id"].toString(), extra[u"name"].toString(), false, false};
        emit changed();
        const QString emulators = m_source[u"emulators"].toString();
        if (emulators.isEmpty())
            return;
        run(emulators, [this, request](const QByteArray &output) {
            if (request != m_request)
                return;
            const QList<Device> found = parseEmulators(m_source, output);
            if (!found.isEmpty()) {
                m_devices += found;
                emit changed();
            }
        });
    });
}
