#pragma once

#include <QList>
#include <QPair>
#include <QString>

// A snippet with its placeholders filled in, and the part to select afterwards.
struct Snippet {
    QString text;
    qsizetype start = -1; // -1: put the cursor at the end
    qsizetype length = 0;
    // Where Tab goes one after the other, each a start and a length. The first is the one above.
    QList<QPair<qsizetype, qsizetype>> stops;

    static Snippet expand(const QString &source);
};

// The snippets of the user: a short word that stands for a longer text.
namespace Snippets {

struct Entry {
    QString word;
    QString language; // its id, or empty for all of them
    QString text; // with $1, ${2:name} and $0 as places to fill in
};

QList<Entry> all();
void save(const QList<Entry> &entries);
// Those of the language come before the ones for all, which they replace if the word is the same.
QList<Entry> forLanguage(const QString &language);
// The one whose word the text ends with, or one without a word.
Entry before(const QString &text, const QString &language);
// The text for a line with this indentation. Tabs in it are one step.
QString indented(const QString &text, const QString &indentation, const QString &step);

} // namespace Snippets
