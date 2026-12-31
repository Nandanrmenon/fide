#pragma once

#include <QDate>
#include <QList>
#include <QString>
#include <QStringList>

// Lines that were replaced: some of the old text by some of the new one. Either may be none.
struct LineChange {
    int oldStart = 0;
    int oldCount = 0;
    int start = 0;
    int count = 0;

    bool operator==(const LineChange &) const = default;
};

QList<LineChange> compareLines(const QStringList &before, const QStringList &now);
// The line of the old text that a line of the new one is, or -1 if it was changed.
int oldLine(const QList<LineChange> &changes, int line);

// Who last changed a line, and how.
struct BlameLine {
    QString commit;
    QString author;
    QDate date;
    QString summary;

    // Reads git blame --porcelain.
    static QList<BlameLine> parse(const QByteArray &output);
};

// Two versions of the same lines, as git writes them into a file when it cannot merge.
struct Conflict {
    int start = 0; // the line with <<<<<<<
    int base = -1; // with |||||||, which is not always there
    int middle = 0; // with =======
    int end = 0; // with >>>>>>>

    enum Keep { Ours, Theirs, Both };
    QStringList kept(const QStringList &lines, Keep keep) const;
    static QList<Conflict> find(const QStringList &lines);
};
