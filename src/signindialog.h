#pragma once

#include <QDialog>
#include <QUrl>

class QLabel;
class QPushButton;

// Signs in to GitHub or GitLab with a code. Closes when that is done.
class SignInDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SignInDialog(const QString &host, QWidget *parent = nullptr);
    ~SignInDialog() override;

private:
    QString m_host;
    QLabel *m_code;
    QLabel *m_note;
    QPushButton *m_open;
    QUrl m_page;
    bool m_done = false;
};
