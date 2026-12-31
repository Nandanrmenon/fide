#include "browserview.h"

#include "icons.h"

#include <QApplication>
#include <QActionGroup>
#include <QDesktopServices>
#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWebEngineNewWindowRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineView>

namespace {

// Keeps logins and local storage between sessions, apart from the user's own browser.
QWebEngineProfile *profile()
{
    static auto *shared = new QWebEngineProfile(QStringLiteral("fide"), qApp);
    return shared;
}

} // namespace

BrowserView::BrowserView(QWidget *parent)
    : QWidget(parent), m_page(new QWebEngineView), m_address(new QLineEdit), m_area(new QScrollArea), m_splitter(new QSplitter(Qt::Vertical))
{
    m_page->setPage(new QWebEnginePage(profile(), m_page));
    auto *bar = new QToolBar;
    for (const auto &[action, icon] : {std::pair(QWebEnginePage::Back, Icons::Back),
                                       std::pair(QWebEnginePage::Forward, Icons::Forward),
                                       std::pair(QWebEnginePage::Reload, Icons::Rotate)}) {
        m_page->pageAction(action)->setIcon(Icons::get(icon));
        bar->addAction(m_page->pageAction(action));
    }
    m_address->setPlaceholderText(tr("Address"));
    m_address->setObjectName(QStringLiteral("address"));
    bar->addWidget(m_address);
    auto *menu = new QMenu(this);
    auto *sizes = new QActionGroup(this);
    const auto addSize = [&](const QString &text, const QSize &size) {
        QAction *action = menu->addAction(text, this, [this, size] { setPageSize(size); });
        action->setCheckable(true);
        sizes->addAction(action);
        return action;
    };
    addSize(tr("Fit the Panel"), {})->setChecked(true);
    addSize(tr("Phone (390 × 844)"), {390, 844});
    addSize(tr("Tablet (820 × 1180)"), {820, 1180});
    addSize(tr("Laptop (1366 × 768)"), {1366, 768});
    menu->addSeparator();
    menu->addAction(tr("Web Developer Tools"), this, &BrowserView::toggleInspector);
    menu->addAction(tr("Open in Your Usual Browser"), this, [this] { QDesktopServices::openUrl(m_page->url()); });
    auto *more = new QToolButton;
    more->setText(tr("More"));
    more->setMenu(menu);
    more->setPopupMode(QToolButton::InstantPopup);
    bar->addWidget(more);

    m_area->setFrameShape(QFrame::NoFrame);
    m_area->setAlignment(Qt::AlignCenter);
    m_area->setWidget(m_page);
    m_area->setWidgetResizable(true);
    m_splitter->addWidget(m_area);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(bar);
    layout->addWidget(m_splitter, 1);
    setMinimumWidth(240);

    connect(m_address, &QLineEdit::returnPressed, this, [this] { load(QUrl::fromUserInput(m_address->text())); });
    connect(m_page, &QWebEngineView::urlChanged, this, [this](const QUrl &url) {
        m_address->setText(url == QUrl(QStringLiteral("about:blank")) ? QString() : url.toDisplayString());
    });
    // There is only one page, so links that ask for a new window open in it.
    connect(m_page->page(), &QWebEnginePage::newWindowRequested, this, [this](QWebEngineNewWindowRequest &request) {
        if (request.isUserInitiated())
            load(request.requestedUrl());
    });
}

void BrowserView::load(const QUrl &url)
{
    if (url.isValid())
        m_page->load(url);
}

void BrowserView::reload()
{
    m_page->reload();
}

void BrowserView::fileSaved()
{
    if (m_page->url().isLocalFile())
        m_page->reload();
}

void BrowserView::setPageSize(const QSize &size)
{
    m_area->setWidgetResizable(size.isEmpty());
    if (!size.isEmpty())
        m_page->resize(size);
}

void BrowserView::toggleInspector()
{
    if (!m_inspector) {
        m_inspector = new QWebEngineView;
        m_inspector->setPage(new QWebEnginePage(profile(), m_inspector));
        m_page->page()->setDevToolsPage(m_inspector->page());
        m_splitter->addWidget(m_inspector);
        m_splitter->setSizes({500, 300});
        return;
    }
    m_page->page()->setDevToolsPage(nullptr);
    delete std::exchange(m_inspector, nullptr);
}
