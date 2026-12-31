#pragma once

#include <QColor>
#include <QIcon>
#include <QJsonValue>
#include <QList>
#include <QPoint>
#include <QTreeWidget>

// A class, function and so on, as a language server names it.
struct Symbol {
    QString name;
    QString container; // where it belongs, or more about it
    QString path; // empty: the file that was asked about
    int kind = 0; // a SymbolKind of the protocol
    int depth = 0; // below other symbols
    QPoint position; // of the name
    int lastLine = 0;

    QString badge() const;
    QColor color() const;
};

// Both forms a server may answer with, in the order of the file.
QList<Symbol> symbolsFromJson(const QJsonValue &answer);
// The headings.
QList<Symbol> markdownSymbols(const QString &text);

// The symbols of the current file as a tree.
class Outline : public QTreeWidget
{
    Q_OBJECT

public:
    explicit Outline(QWidget *parent = nullptr);

    void setSymbols(const QList<Symbol> &symbols);
    // Selects the innermost symbol around a line.
    void follow(int line);

signals:
    void chosen(QPoint position);

private:
    QList<Symbol> m_symbols;
    QList<QTreeWidgetItem *> m_items;
};
