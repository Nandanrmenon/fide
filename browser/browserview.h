#pragma once

#include "browsermodule.h"

#include <QUrl>
#include <QWidget>

class QLineEdit;
class QScrollArea;
class QSplitter;
class QWebEngineView;

class BrowserView : public QWidget
{
    Q_OBJECT

public:
    explicit BrowserView(QWidget *parent = nullptr);

public slots:
    void load(const QUrl &url);
    void reload();
    // Shows changes to a page opened as a file; servers take care of that themselves.
    void fileSaved();

private:
    void setPageSize(const QSize &size);
    void toggleInspector();

    QWebEngineView *m_page;
    QWebEngineView *m_inspector = nullptr;
    QLineEdit *m_address;
    QScrollArea *m_area;
    QSplitter *m_splitter;
};

class BrowserPlugin : public QObject, public BrowserModule
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "io.github.nahnah.Fide.BrowserModule/1")
    Q_INTERFACES(BrowserModule)

public:
    QWidget *create(QWidget *parent) override { return new BrowserView(parent); }
};
