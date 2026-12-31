#pragma once

#include "settings.h"

#include <QTextCursor>

class QTextBlock;
class QTextDocument;

// Changes to the text that work on any cursor, so that they can be done at several places.
namespace Editing {

// The first and last line of the selection. One that ends at the start of a line does not include it.
QPair<QTextBlock, QTextBlock> selectedLines(const QTextCursor &cursor);

void newLine(QTextCursor &cursor, const Settings::Editor &settings);
void insertIndent(QTextCursor &cursor, const Settings::Editor &settings);

void duplicateLines(QTextCursor &cursor);
// By one line. Returns false at the start or end of the text.
bool moveLines(QTextCursor &cursor, bool down);
void deleteLines(QTextCursor &cursor);

// The other bracket of the one at this position, or -1. Those in strings and comments are left out.
int matchingBracket(const QTextDocument *document, int position);
// The name at a position with what it belongs to, such as a.b for the b in a.b.c, or an empty string.
QString expressionAt(const QString &line, int column);
// What the highlighter found at a position: a Highlighter::Token, or -1.
int tokenAt(const QTextBlock &block, int column);

// Whether the lines after this one belong to it, and the last of them.
bool startsFold(const QTextBlock &block, int tabWidth);
QTextBlock foldEnd(const QTextBlock &block, int tabWidth);

// The indentation in columns, or -1 for a blank line.
int leadingColumns(const QString &text, int tabWidth);

} // namespace Editing
