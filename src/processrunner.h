#pragma once

#include <QMap>
#include <QObject>
#include <QProcess>
#include <QStringDecoder>

// Ends the QProcess children of a widget. Called in its destructor: a QProcess that is deleted
// while it runs still reports its end, which would reach a widget that is half gone.
void endProcesses(QObject *owner);

// Runs one program at a time, together with everything it starts itself.
class ProcessRunner : public QObject
{
    Q_OBJECT

public:
    explicit ProcessRunner(QObject *parent = nullptr);
    ~ProcessRunner() override;

    // Returns an error message, or an empty string if the program is being started.
    QString start(const QString &program, const QStringList &arguments, const QString &folder,
                  const QMap<QString, QString> &environment = {});
    bool isRunning() const { return m_process.state() != QProcess::NotRunning; }
    void write(const QByteArray &data) { m_process.write(data); }
    // Asks the program and its children to end, and kills them if they do not.
    void stop();

    // Without color codes and with \n line endings.
    static QString clean(QString text);

signals:
    void output(const QString &text);
    // stopped: ended because of stop().
    void finished(int exitCode, bool stopped);

private:
    void end(bool force);

    QProcess m_process;
    QStringDecoder m_decoder;
    QString m_partial; // an unfinished color code or line ending
    qint64 m_pid = 0;
    bool m_stopping = false;
};
