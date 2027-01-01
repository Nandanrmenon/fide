#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>

class QNetworkAccessManager;

// A program that writes code with a language model, and that the chat can talk to.
struct Agent {
    QString id; // as in the registry of the protocol
    QString name;
    QString description;
    QString package; // of npm, with its version
    QStringList arguments;
    QHash<QString, QString> variables;
    QString program; // used instead of the package if it is installed
    // For those that take a key of their company.
    QString keyVariable;
    QString keyMethod; // the kind of sign-in that reads it; empty if none is needed
    QUrl keyPage;

    // Empty if neither the program nor npx is there.
    QStringList command() const;
    bool isInstalled() const;
};

// Those Fide knows, and all others of https://agentclientprotocol.com that npm has.
class Agents : public QObject
{
    Q_OBJECT

public:
    static Agents *instance();

    // The best known ones first; how many these are is in known().
    QList<Agent> all() const;
    static qsizetype known();
    std::optional<Agent> find(const QString &id) const;
    // Reads the registry again if that was long ago. Answers with changed.
    void update();
    static QList<Agent> parse(const QByteArray &registry);

    // The one the user chose last; empty at first.
    static QString current();
    static void setCurrent(const QString &id);
    // Whether the user let Fide download it.
    static bool isAccepted(const QString &id);
    static void accept(const QString &id);
    // Whether there is a key for it in the password store.
    static bool hasKey(const QString &id);
    static void setHasKey(const QString &id, bool has);
    static QString keyName(const QString &id) { return QStringLiteral("agent/") + id; }

signals:
    void changed();

private:
    explicit Agents(QObject *parent);

    QNetworkAccessManager *m_network;
};
