#pragma once

#include "project.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

// Creates a project from one of the templates in the installed plugins.
class NewProjectDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NewProjectDialog(QWidget *parent = nullptr);

    // The command that creates the project, and the folder it creates.
    Command command() const;
    QString projectFolder() const;

private:
    struct Option {
        QJsonObject json;
        QWidget *widget = nullptr;
        QLineEdit *text = nullptr;
        QComboBox *choice = nullptr;
        QList<QCheckBox *> flags;
        QString value() const;
    };

    void fillTemplates();
    void showOptions();
    void updateState();
    bool isUsed(const Option &option) const;
    QJsonObject current() const;

    QList<QJsonObject> m_templates;
    QList<Option> m_options;
    QComboBox *m_kind;
    QLineEdit *m_name;
    QLineEdit *m_location;
    QWidget *m_optionArea = nullptr;
    QFormLayout *m_form;
    QLabel *m_problem;
    QPushButton *m_create;
};
