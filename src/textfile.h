#pragma once

#include <QByteArray>
#include <QString>

// A UTF-8 text file whose line endings and byte order mark survive a load/save round trip.
struct TextFile {
    QString text; // always uses \n
    bool crlf = false;
    bool bom = false;

    // Of the bytes on disk, to notice when another program changes the file.
    QByteArray checksum;

    static bool load(const QString &path, TextFile *out, QString *error);
    bool save(const QString &path, QString *error);
};
