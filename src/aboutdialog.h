#pragma once

#include <QDialog>

// What Fide is, its version and license, and where to find more.
class AboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(QWidget *parent = nullptr);

    // What helps to find the cause of a problem: the versions of Fide, Qt and the system.
    static QString details();
};
