#pragma once

#include "project.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

class NewProjectDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NewProjectDialog(QWidget *parent = nullptr);

    // The command that creates the project, and the folder it creates.
    Command command() const;
    QString projectFolder() const;

private:
    void updateState();
    int kind() const;

    QComboBox *m_kind;
    QLineEdit *m_name;
    QLineEdit *m_location;
    QWidget *m_flutterOptions;
    QLineEdit *m_organization;
    QComboBox *m_template;
    QList<QCheckBox *> m_platforms;
    QLabel *m_problem;
    QPushButton *m_create;
};
