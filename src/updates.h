#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>

#include <memory>

class QNetworkReply;
class QProcess;
class QUrl;

// Looks for a newer version of Fide once a day. Linux systems do this for the packages they
// installed, so there it is off unless the user wants it. On Windows and macOS it also installs it.
class Updates : public QObject
{
    Q_OBJECT

public:
    static Updates *instance();
    ~Updates() override;

    static bool isEnabled();
    static void setEnabled(bool on);
    // Does nothing if it is off or was done today.
    void check();
    // The version that is offered, or an empty string.
    static QString available();
    static void skip(const QString &version);
    // Where to download it, and what is new in it.
    static QString page();
    static QString notesPage(const QString &version);

    enum State { Idle, Downloading, Unpacking, Ready };
    State state() const { return m_state; }
    // For the user, while it is downloaded.
    QString progress() const { return m_progress; }
    // Why the last try failed.
    QString error() const { return m_error; }
    // Whether Fide can replace itself with the version that is offered.
    static bool canInstall();
    // Goes on in the background until the state is Ready, or Idle with an error.
    void download();
    void download(const QUrl &url, const QString &sha256);
    void cancel();

    // Installs it once the program has ended its event loop, and opens the projects afterwards.
    void installAtExit(const QStringList &projects);
    // For the end of main(). Returns an error message, or an empty string.
    QString finish();
    // For the start of main(): the projects that were open before the update.
    static QStringList projectsToOpen();
    // Puts the new version of a program in the place of the old one, which is moved to another folder.
    static bool replace(const QString &app, const QString &fresh, const QString &old);
    static inline QString appForTesting; // instead of the Fide.app this runs from

    // The version in the file about the latest release, see packaging/repository.sh.
    static QString versionIn(const QByteArray &answer);
    // The checksum of its installer for "windows" or "macos".
    static QString checksumIn(const QByteArray &answer, const QString &system);

signals:
    void changed();

private:
    using QObject::QObject;
    void setState(State state, const QString &error = {});
    bool save();
    void unpack();

    bool m_busy = false;
    State m_state = Idle;
    QString m_progress;
    QString m_error;
    QPointer<QNetworkReply> m_reply;
    std::unique_ptr<QTemporaryDir> m_folder;
    QFile m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    QPointer<QProcess> m_unpack;
    bool m_install = false;
};
