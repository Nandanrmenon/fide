#pragma once

#include <QWidget>

class QListWidget;

class WelcomeWindow : public QWidget
{
    Q_OBJECT

public:
    explicit WelcomeWindow(QWidget *parent = nullptr);

private:
    void open(const QString &path);
    void fillRecent();

    QListWidget *m_recent;
};
