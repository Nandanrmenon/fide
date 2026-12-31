#include "flutterdevices.h"

#include "fluttersdk.h"
#include "tools.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

QList<FlutterDevice> FlutterDevices::parseDevices(const QByteArray &output)
{
    // Flutter may print notices, such as an available upgrade, around the JSON.
    const qsizetype start = output.startsWith('[') ? 0 : output.indexOf("\n[") + 1;
    const qsizetype end = output.lastIndexOf(']');
    QList<FlutterDevice> out;
    const QJsonArray devices = QJsonDocument::fromJson(output.sliced(start, qMax<qsizetype>(0, end + 1 - start))).array();
    for (const QJsonValue &d : devices) {
        const QString id = d[u"id"].toString();
        if (!id.isEmpty() && d[u"isSupported"].toBool(true))
            out << FlutterDevice{id, d[u"name"].toString(id), d[u"emulator"].toBool(), false};
    }
    return out;
}

QList<FlutterDevice> FlutterDevices::parseEmulators(const QByteArray &output)
{
    QList<FlutterDevice> out;
    const QStringList lines = QString::fromUtf8(output).split(u'\n');
    for (const QString &line : lines) {
        const QStringList columns = line.split(u'•'); // id, name, manufacturer, platform
        if (columns.size() >= 4 && columns[0].trimmed() != u"Id")
            out << FlutterDevice{columns[0].trimmed(), columns[1].trimmed(), true, true};
    }
    return out;
}

void FlutterDevices::flutter(const QStringList &arguments, std::function<void(const QByteArray &)> callback)
{
    auto *process = new QProcess(this);
    process->setProcessEnvironment(Tools::environment());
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
    process->start(FlutterSdk::findFlutter(), arguments);
    process->closeWriteChannel();
}

void FlutterDevices::refresh()
{
    if (FlutterSdk::findFlutter().isEmpty()) {
        clear();
        return;
    }
    const int request = ++m_request;
    // One after the other: Flutter commands wait for each other's lock anyway.
    flutter({QStringLiteral("devices"), QStringLiteral("--machine")}, [this, request](const QByteArray &output) {
        if (request != m_request)
            return;
        m_devices = parseDevices(output);
        emit changed();
        flutter({QStringLiteral("emulators")}, [this, request](const QByteArray &output) {
            if (request != m_request)
                return;
            const QList<FlutterDevice> emulators = parseEmulators(output);
            if (!emulators.isEmpty()) {
                m_devices += emulators;
                emit changed();
            }
        });
    });
}

void FlutterDevices::clear()
{
    ++m_request;
    m_devices.clear();
    emit changed();
}
