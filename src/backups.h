#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <functional>

// Copies of text that is not saved yet, so that a crash does not take it along. Every running
// Fide has a folder of its own, and what is left in the folder of an ended one is offered to the user.
namespace Backups {

struct Backup {
    QString file; // of the backup itself
    QString path; // of the file it belongs to
    QString text;
    QByteArray checksum; // of the file on disk when the changes were made
};

void save(const QString &path, const QString &text, const QByteArray &checksum);
void remove(const QString &path);

// Those of programs that ended without removing them.
QList<Backup> leftBehind(const std::function<bool(const QString &path)> &wanted);
void discard(const Backup &backup);

// As if the program had crashed and was started again.
void crashForTesting();

} // namespace Backups
