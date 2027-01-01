#pragma once

#include "processrunner.h"

#include <QDialog>
#include <QList>
#include <QTimer>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QToolButton;

// Copies a repository from a server with git clone. Accepted once it is there. Lists those of the
// user's accounts, and finds others.
class CloneDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CloneDialog(QWidget *parent = nullptr);
    ~CloneDialog() override;

    QString folder() const;

    // What git needs for what the user may have copied: the address of a page in the repository,
    // or only owner/name, which is one on GitHub.
    static QString address(const QString &text);
    // How git would call the folder.
    static QString nameOf(const QString &address);
    static bool isAddress(const QString &text);

    void reject() override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum Filter { All, Mine, GitHub, GitLab };
    struct Found {
        QString name;
        QString address;
        QString about;
        QString host;
        bool mine = false;
    };

    QString url() const;
    void readAccounts();
    void search();
    void read(const QString &host, const QString &path, bool mine, int search);
    void showFound();
    bool isWanted(const QString &host, bool mine) const;
    void signIn(const QString &host);

    void updateState();
    void clone(const QString &token);
    void finished(int code, bool stopped);
    void removeRest();

    QLineEdit *m_address; // or what to search for
    QComboBox *m_filter;
    QListWidget *m_list;
    QLabel *m_empty; // instead of an empty list
    QToolButton *m_gitHub;
    QToolButton *m_gitLab;
    QList<Found> m_found;
    QTimer m_searchTimer;
    int m_search = 0;
    int m_waiting = 0; // answers that are still to come
    QString m_problem; // of the last one
    QLineEdit *m_name;
    QLineEdit *m_location;
    QPushButton *m_browse;
    QPushButton *m_clone;
    QLabel *m_note;
    QProgressBar *m_progress;
    ProcessRunner m_runner;
    QString m_output;
    QString m_target; // that did not exist before
    bool m_busy = false;
    bool m_usedToken = false;
};
