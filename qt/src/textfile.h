#pragma once

#include <QString>

// A UTF-8 text file whose line endings and byte order mark survive a load/save round trip.
struct TextFile {
    QString text; // always uses \n
    bool crlf = false;
    bool bom = false;

    static bool load(const QString &path, TextFile *out, QString *error);
    bool save(const QString &path, QString *error) const;
};
