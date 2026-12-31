#pragma once

#include <QObject>

// Looks for a newer version of Fide once a day. Linux systems do this for the packages they
// installed, so there it is off unless the user wants it.
class Updates : public QObject
{
    Q_OBJECT

public:
    static Updates *instance();

    static bool isEnabled();
    static void setEnabled(bool on);
    // Does nothing if it is off or was done today.
    void check();
    // The version that is offered, or an empty string.
    static QString available();
    static void skip(const QString &version);
    // Where to download it.
    static QString page();

    // The version in the file about the latest release, see packaging/repository.sh.
    static QString versionIn(const QByteArray &answer);

signals:
    void changed();

private:
    using QObject::QObject;
    bool m_busy = false;
};
