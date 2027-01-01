#pragma once

#include <QDialog>
#include <QUrl>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

// Where to push a project that is not on a server yet: to a new repository on GitHub or GitLab,
// which this creates in the account of the user, or to one that is there already.
class PublishDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PublishDialog(const QString &folder, QWidget *parent = nullptr);
    ~PublishDialog() override;

signals:
    // The repository is there and can be pushed to.
    void ready(const QString &address);

private:
    enum Place { GitHub, GitLab, Address };

    Place place() const;
    QString host() const;
    QString name() const; // of the service
    bool isInstalled() const;
    void updateState();
    void go();
    void signIn();
    void endSignIn();
    void create();
    void created(int status, const QByteArray &answer);

    QFormLayout *m_form;
    QComboBox *m_place;
    QLineEdit *m_name;
    QCheckBox *m_private;
    QLineEdit *m_address;
    QLabel *m_code; // to enter on the website
    QLabel *m_note;
    QPushButton *m_go;
    QString m_signingIn; // the server
    QUrl m_codePage;
    QString m_error;
    bool m_busy = false;
};
