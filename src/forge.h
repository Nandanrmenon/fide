#pragma once

#include <QJsonArray>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <functional>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QToolButton;

// The website a repository is on, such as GitHub, as far as its address tells.
struct Forge {
    enum Kind { None, GitHub, GitLab, Bitbucket, Gitea };
    enum View { Requests, Issues, Runs };

    Kind kind = None;
    QString host; // with the port if there is one
    QString path; // owner/name
    bool secure = true;

    // From what git calls the URL of a remote. User names and passwords in it are left out.
    static Forge parse(const QString &remote);

    bool operator==(const Forge &) const = default;
    QString name() const;
    QString viewName(View view) const;
    QUrl home() const { return page({}); }
    QUrl commit(const QString &hash) const;
    // The line counts from 0; -1 is for the whole file.
    QUrl file(const QString &commit, const QString &file, int line = -1) const;
    QUrl newRequest(const QString &branch) const;

    // Its own command line program, which has the user's account. Empty if Fide knows none.
    QString program() const;
    QStringList list(View view) const;
    QStringList changes(const QString &number) const;
    QStringList checkOut(const QString &number) const;
    QStringList signIn() const;

private:
    QUrl page(const QString &rest, const QString &query = {}, const QString &fragment = {}) const;
    QStringList repository() const;
};

// A pull request, an issue or a build.
struct ForgeItem {
    enum State { Open, Draft, Issue, Running, Good, Bad, Other };
    QString number;
    QString title;
    QString detail;
    QUrl url;
    State state = Open;

    static QList<ForgeItem> parse(Forge::Kind kind, Forge::View view, const QJsonArray &json);
};

// The page of the Git panel with them.
class ForgePage : public QWidget
{
    Q_OBJECT

public:
    explicit ForgePage(QWidget *parent = nullptr);

    void setForge(const Forge &forge);
    void setBranch(const QString &branch) { m_branch = branch; }
    // Asks the service, which only happens while the page is visible.
    void load();

    using Answer = std::function<void(bool ok, const QByteArray &output, const QByteArray &errors)>;
    // Runs a program in the project.
    std::function<void(const QString &program, const QStringList &arguments, Answer answer)> run;

    static void openUrl(const QUrl &url);

signals:
    void patchRead(const QString &title, const QString &patch);
    void checkOutRequested(const QStringList &arguments);
    // The program asks things in a terminal.
    void signInRequested(const QString &command);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void showItems(const QList<ForgeItem> &items);
    void showNote(const QString &text, bool signIn = false);
    void showMenu(const QPoint &at);
    void showChanges(const ForgeItem &item);

    Forge m_forge;
    QString m_branch;
    QComboBox *m_view;
    QToolButton *m_refresh;
    QPushButton *m_new;
    QListWidget *m_list;
    QWidget *m_message;
    QLabel *m_note;
    QPushButton *m_signIn;
    QList<ForgeItem> m_items;
    int m_request = 0;
    bool m_loaded = false;
};
