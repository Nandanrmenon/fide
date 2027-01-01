#pragma once

#include "project.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

// What it takes to create a project from a template.
struct NewProject {
    QString folder;
    QString plugin; // id of the plugin the template belongs to
    QHash<QString, QString> files; // by path in the folder
    Command command; // creates the folder, or runs in it after the files were written; may be empty

    // Writes the files. Returns an error message, or an empty string.
    QString writeFiles() const;
};

// Creates a project from one of the templates of all plugins, installed or not.
class NewProjectDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NewProjectDialog(QWidget *parent = nullptr);

    void select(const QString &name);
    NewProject project() const;

private:
    struct Template {
        QString plugin;
        QString pluginName;
        QString category;
        bool installed = false;
        QJsonObject json;
    };
    struct Option {
        QJsonObject json;
        QWidget *widget = nullptr;
        QLineEdit *text = nullptr;
        QComboBox *choice = nullptr;
        QList<QCheckBox *> flags;
        QString value() const;
    };

    void applyFilter();
    void showOptions();
    void updateState();
    bool isUsed(const Option &option) const;
    Template current() const;
    QString projectFolder() const;
    bool isAvailable(const QString &program) const;

    QList<Template> m_templates;
    QList<Option> m_options;
    QLineEdit *m_filter;
    QTreeWidget *m_list;
    QLabel *m_icon;
    QLabel *m_title;
    QLabel *m_about;
    QLineEdit *m_name;
    QLineEdit *m_location;
    QFormLayout *m_form;
    QLabel *m_problem;
    QPushButton *m_create;
};
