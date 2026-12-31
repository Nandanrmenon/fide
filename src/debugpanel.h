#pragma once

#include "debugger.h"

#include <QWidget>

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

// The state of the program that is debugged: where it is, its variables and the breakpoints.
class DebugPanel : public QWidget
{
    Q_OBJECT

public:
    DebugPanel(Debugger *debugger, const QList<QAction *> &actions, QWidget *parent = nullptr);

    void setRoot(const QString &root) { m_root = root; }
    QStringList watches() const { return m_watches; }
    void setWatches(const QStringList &watches);
    void addWatch(const QString &expression);

signals:
    void locationRequested(const QString &path, QPoint position);

private:
    void showState();
    void showFrames();
    void showVariables();
    void showBreakpoints();
    void load(QTreeWidgetItem *item);
    QTreeWidgetItem *add(QTreeWidgetItem *parent, const DebugVariable &variable);
    static QString pathOf(const QTreeWidgetItem *item);

    Debugger *m_debugger;
    QString m_root;
    QStringList m_watches;
    QLabel *m_status;
    QComboBox *m_threads;
    QTreeWidget *m_frames;
    QTreeWidget *m_variables;
    QTreeWidget *m_breakpoints;
    QLineEdit *m_expression;
    QTreeWidgetItem *m_watchItem = nullptr;
    QSet<QString> m_open; // the names of expanded items, which stay open from step to step
    QHash<QString, QString> m_values; // of the step before, to mark what changed
    bool m_filling = false;
};
