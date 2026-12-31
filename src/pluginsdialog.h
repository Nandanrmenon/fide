#pragma once

#include <QDialog>

class QLineEdit;
class QTreeWidget;

// Lists the plugins and installs or removes them.
class PluginsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PluginsDialog(QWidget *parent = nullptr);

    // Shows the dialog and applies changes to all windows. Returns whether there were any.
    static bool manage(QWidget *parent);

private:
    void fill();
    void applyFilter();
    void toggle(const QString &id);
    void addFile();

    QLineEdit *m_filter;
    QTreeWidget *m_list;
};
