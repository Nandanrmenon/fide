#pragma once

#include "languages.h"

#include <QHash>
#include <QMap>
#include <QObject>

class QNetworkAccessManager;
class ServerInstall;

// Language servers that Fide installs itself, each into a folder of its own, following the
// "managed" entry of the server in its plugin. Servers may share a folder.
class ManagedServers : public QObject
{
    Q_OBJECT

public:
    static ManagedServers *instance();
    ~ManagedServers() override;

    // Whether Fide knows how to install the server on this system.
    static bool available(const ServerInfo &server);
    static bool isInstalled(const ServerInfo &server);
    // The command with the full path of the program Fide installed for the server, or an empty list.
    // Words with ${dir} are files in there, for a program that comes from elsewhere, such as node.
    static QStringList find(const ServerInfo &server, const QStringList &command);
    // What a program needs in its environment, if Fide installed it.
    static QMap<QString, QString> environment(const QString &program);
    static QString folder(const ServerInfo &server);
    // Where it is installed from, for the user.
    static QString source(const ServerInfo &server);

    // Goes on in the background; ends with finished().
    void install(const ServerInfo &server);
    bool isInstalling(const ServerInfo &server) const;
    QString progress(const ServerInfo &server) const;
    void cancel(const ServerInfo &server);
    // Returns an error message, or an empty string.
    QString remove(const ServerInfo &server);

signals:
    void progressChanged();
    // The error is empty if it was installed or canceled.
    void finished(const ServerInfo &server, const QString &error);

private:
    explicit ManagedServers(QObject *parent);

    QNetworkAccessManager *m_network;
    QHash<QString, ServerInstall *> m_installs; // by folder
};
