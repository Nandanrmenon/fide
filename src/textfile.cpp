#include "textfile.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QSaveFile>
#include <QUtf8StringView>

namespace {

QByteArray checksumOf(const QByteArray &bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha1);
}

} // namespace

bool TextFile::load(const QString &path, TextFile *out, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return false;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *error = file.errorString();
        return false;
    }

    out->checksum = checksumOf(bytes);
    out->bom = bytes.startsWith("\xEF\xBB\xBF");
    // Opening these would corrupt them on save.
    if (!QUtf8StringView(bytes).isValidUtf8() || bytes.contains('\0')) {
        *error = QCoreApplication::translate("TextFile", "This is not a UTF-8 text file.");
        return false;
    }
    out->text = QString::fromUtf8(out->bom ? bytes.sliced(3) : bytes);

    const qsizetype crlf = out->text.count(QStringLiteral("\r\n"));
    out->crlf = crlf > 0 && crlf * 2 >= out->text.count(u'\n');
    out->text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return true;
}

bool TextFile::save(const QString &path, QString *error)
{
    QString content = text;
    if (crlf)
        content.replace(u'\n', QStringLiteral("\r\n"));
    QByteArray bytes = content.toUtf8();
    if (bom)
        bytes.prepend("\xEF\xBB\xBF");

    // Writes to a temporary file first, so a failed save cannot truncate the original.
    QSaveFile file(path);
    file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        *error = file.errorString();
        return false;
    }
    checksum = checksumOf(bytes);
    return true;
}
