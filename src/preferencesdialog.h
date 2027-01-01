#pragma once

#include <QDialog>
#include <functional>

// Changes are saved and announced as they are made.
class PreferencesDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PreferencesDialog(QWidget *parent = nullptr);
    ~PreferencesDialog() override;

signals:
    void changed();

private:
    void set(const QString &key, const QJsonValue &value);
    QWidget *appearancePage();
    QWidget *editorPage();
    QWidget *programsPage();
    QWidget *shortcutsPage();
    QWidget *snippetsPage();
    QWidget *languagesPage();

    QList<std::function<void()>> m_programs; // update the rows of the programs
};
