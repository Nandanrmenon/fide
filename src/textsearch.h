#pragma once

#include <QJsonArray>
#include <QList>
#include <QRegularExpression>
#include <QString>

namespace TextSearch {

struct Options { bool matchCase = false; bool wholeWord = false; bool regex = false; };

struct Match {
    int line;
    int column;
    int length;
    QString lineText;
    QString replacement;
};

QRegularExpression pattern(const QString &query, const Options &options);
// Searches line by line. In regex mode the replacement may use $1, $2, ... and $&.
QList<Match> find(const QString &text, const QRegularExpression &pattern, const QString &replacement = {},
                  bool regexReplacement = false, qsizetype limit = -1);
// The replacements as LSP text edits.
QJsonArray edits(const QList<Match> &matches);
QString replaced(const QString &text, const QList<Match> &matches);

} // namespace TextSearch
