#pragma once

#include <QList>
#include <QPlainTextEdit>

struct DiffLine {
    enum Kind { Same, Added, Removed, Hunk, Note, File };
    Kind kind;
    QString text;
    int line = -1; // in the new file, from 0
    QString file; // only of patches

    // Reads the output of git diff. Without changed lines, as for binary files, it is all notes.
    static QList<DiffLine> parse(const QString &diff);
    // The same for several files, each with its name above, and what comes before them.
    static QList<DiffLine> parsePatch(const QString &patch);
};

// Shows what changed in a file. A double click on a line opens the file there.
class DiffView : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit DiffView(QWidget *parent = nullptr);

    QString path() const { return m_path; }
    void setPath(const QString &path);
    // Keeps the place if it is the same file.
    void setDiff(const QString &diff);
    // Changes of several files, whose names are relative to the root of the repository.
    void setPatch(const QString &patch, const QString &root);

signals:
    void lineActivated(const QString &path, QPoint position);

protected:
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void activate();
    void showLines();

    QString m_path;
    QString m_diff;
    QString m_root; // of a patch
    QList<DiffLine> m_lines;
};
