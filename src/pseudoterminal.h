#pragma once

#include <QObject>
#include <QProcessEnvironment>
#include <QSize>

#include <memory>

// Runs a program in a terminal of its own: a pseudoterminal, or a pseudoconsole on Windows.
class Pty : public QObject
{
    Q_OBJECT

public:
    explicit Pty(QObject *parent = nullptr);
    // Ends the program, as closing a terminal window does.
    ~Pty() override;

    // Returns an error message, or an empty string if the program is being started.
    QString start(const QString &program, const QStringList &arguments, const QString &folder,
                  const QProcessEnvironment &environment, QSize size);
    void write(const QByteArray &data);
    void resize(QSize size);

signals:
    void received(const QByteArray &data);
    // After all output. The code is -1 if the program could not be started.
    void finished(int exitCode);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
