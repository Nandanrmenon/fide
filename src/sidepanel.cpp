#include "sidepanel.h"

#include "browsermodule.h"
#include "emulatorpanel.h"
#include "icons.h"
#include "plugins.h"
#include "processrunner.h"
#include "project.h"
#include "settings.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QLabel>
#include <QMenu>
#include <QRegularExpression>
#include <QSplitter>
#include <QTabBar>

namespace {

const QString kBrowser = QStringLiteral("browser"); // the plugin, and the panel for the user's own app
constexpr int kOutlineWidth = 260, kPluginWidth = 440;

} // namespace

SidePanel::SidePanel(QWidget *parent) : QTabWidget(parent)
{
    setObjectName(QStringLiteral("sidePanel"));
    setDocumentMode(true);
    setTabsClosable(true);
    setMovable(true);
    hide();
    connect(this, &QTabWidget::tabCloseRequested, this, [this](int index) { remove(widget(index)); });
}

int SidePanel::addIconTab(QTabWidget *tabs, QWidget *page, const QIcon &icon, const QString &name)
{
    const int index = tabs->addTab(page, icon, {});
    tabs->setTabToolTip(index, name);
    tabs->tabBar()->setAccessibleTabName(index, name); // for screen readers
    return index;
}

void SidePanel::addFixed(QWidget *page, const QIcon &icon, const QString &name)
{
    const int index = addIconTab(this, page, icon, name);
    for (const auto side : {QTabBar::LeftSide, QTabBar::RightSide})
        tabBar()->setTabButton(index, side, nullptr);
}

int SidePanel::widthOf(const QWidget *side)
{
    const auto *splitter = qobject_cast<const QSplitter *>(side->parentWidget());
    return splitter && !side->isHidden() ? splitter->sizes().value(splitter->indexOf(const_cast<QWidget *>(side))) : 0;
}

void SidePanel::setWidthOf(QWidget *side, int width)
{
    auto *splitter = qobject_cast<QSplitter *>(side->parentWidget());
    if (!splitter)
        return;
    QList<int> sizes = splitter->sizes();
    int &now = sizes[splitter->indexOf(side)];
    sizes[1] = qMax(0, sizes[1] + now - width); // the editor is in the middle
    now = width;
    splitter->setSizes(sizes);
}

void SidePanel::reveal(QWidget *side, int width)
{
    side->show();
    if (!side->isVisible())
        return; // neither is the window, so there are no widths yet
    // The splitter would only make room for it later.
    QCoreApplication::sendPostedEvents(side->parentWidget(), QEvent::LayoutRequest);
    if (widthOf(side) < width)
        setWidthOf(side, width);
}

bool SidePanel::hasPluginPages() const
{
    for (int i = 0; i < count(); ++i)
        if (!widget(i)->property("panel").toString().isEmpty())
            return true;
    return false;
}

bool SidePanel::hasBrowser()
{
    return Plugins::isInstalled(kBrowser) && BrowserModule::load();
}

QList<QJsonObject> SidePanel::panels() const
{
    QList<QJsonObject> out = Plugins::entries(QStringLiteral("panels"));
    out.removeIf([this](const QJsonObject &panel) { return !Project::matches(panel[u"when"], m_root); });
    return out;
}

QJsonObject SidePanel::panel(const QString &id) const
{
    for (const QJsonObject &panel : panels())
        if (panel[u"id"].toString() == id)
            return panel;
    return {};
}

QWidget *SidePanel::page(const QString &id) const
{
    for (int i = 0; i < count(); ++i)
        if (widget(i)->property("panel").toString() == id)
            return widget(i);
    return nullptr;
}

void SidePanel::setProject(const QString &root)
{
    const bool changed = root != m_root;
    m_root = root;
    if (changed) {
        m_links.clear();
        m_command = {};
    }
    for (int i = count() - 1; i >= 0; --i) {
        const QString id = widget(i)->property("panel").toString();
        if (id.isEmpty())
            continue; // not from a plugin
        const QJsonObject current = panel(id);
        const bool web = current[u"type"].toString() == u"web";
        if (current.isEmpty() || (web && (changed || !hasBrowser())))
            remove(widget(i));
    }
}

void SidePanel::fillMenu(QMenu *menu)
{
    for (const QJsonObject &panel : panels()) {
        const QString id = panel[u"id"].toString();
        // Without the browser there is only something to open once a program printed its address.
        if (panel[u"type"].toString() == u"web" && !hasBrowser() && !m_links.contains(id))
            continue;
        menu->addAction(panel[u"name"].toString(), this, [this, id] { open(id); });
    }
}

QWidget *SidePanel::add(const QJsonObject &panel)
{
    const QString id = panel[u"id"].toString();
    QWidget *added = nullptr;
    if (panel[u"type"].toString() == u"android-emulator")
        added = new EmulatorPanel;
    else if (panel[u"type"].toString() == u"web" && hasBrowser())
        added = BrowserModule::load()->create(nullptr);
    if (!added)
        return nullptr;
    added->setProperty("panel", id);
    const QString name = panel[u"name"].toString();
    if (panel[u"type"].toString() == u"android-emulator")
        addIconTab(this, added, Icons::get(Icons::Phone), name);
    else if (id == kBrowser)
        addIconTab(this, added, Icons::get(Icons::Globe), name);
    else
        addTab(added, name); // nobody could tell several web pages apart by an icon
    return added;
}

void SidePanel::remove(QWidget *page)
{
    removeTab(indexOf(page));
    page->deleteLater(); // and with it the program that serves it
    if (hasPluginPages())
        return;
    // As it was before the plugin needed it.
    if (m_narrow > 0 && widthOf(this) > 0)
        setWidthOf(this, m_narrow);
    m_narrow = 0;
    setVisible(count() > 0 && Settings::panelShown(QStringLiteral("rightPanel")));
}

void SidePanel::open(const QString &id)
{
    const QJsonObject description = panel(id);
    if (description.isEmpty())
        return;
    QWidget *existing = page(id);
    const bool first = !hasPluginPages();
    QWidget *shown = existing ? existing : add(description);
    const QUrl url = m_links.value(id, QUrl(description[u"url"].toString()));
    if (!shown) {
        if (!url.isEmpty())
            QDesktopServices::openUrl(url);
        return;
    }
    if (first)
        m_narrow = widthOf(this) > 0 ? widthOf(this) : kOutlineWidth;
    reveal(this, first ? kPluginWidth : 80);
    setCurrentWidget(shown);
    if (existing || description[u"type"].toString() != u"web")
        return;
    if (!url.isEmpty())
        QMetaObject::invokeMethod(shown, "load", Q_ARG(QUrl, url));
    else if (description.contains(u"command"))
        startProgram(description, shown);
}

void SidePanel::openUrl(const QString &id, const QUrl &url)
{
    m_links[id] = url;
    if (QWidget *existing = page(id)) {
        show();
        setCurrentWidget(existing);
        QMetaObject::invokeMethod(existing, "load", Q_ARG(QUrl, url));
    } else {
        open(id);
    }
}

bool SidePanel::openEmulator(const QString &device)
{
    for (const QJsonObject &description : panels()) {
        if (description[u"type"].toString() != u"android-emulator")
            continue;
        const QList<Emulator> known = Emulator::all();
        if (std::none_of(known.begin(), known.end(), [&](const Emulator &e) { return e.id == device; }))
            return false;
        open(description[u"id"].toString());
        auto *emulator = qobject_cast<EmulatorPanel *>(currentWidget());
        return emulator && emulator->open(device);
    }
    return false;
}

// ---- Addresses printed by programs ----

QUrl SidePanel::findUrl(const QString &pattern, const QString &line)
{
    const auto match = QRegularExpression(pattern).match(line);
    QUrl url(match.captured(match.lastCapturedIndex()));
    if (!match.hasMatch() || !url.isValid() || (url.scheme() != u"http" && url.scheme() != u"https"))
        return {};
    if (url.host() == u"0.0.0.0" || url.host() == u"::") // means every address of this computer
        url.setHost(QStringLiteral("localhost"));
    return url;
}

void SidePanel::startProgram(const QJsonObject &panel, QWidget *page)
{
    auto *runner = new ProcessRunner(page);
    const QString pattern = panel[u"openFrom"].toString(this->panel(kBrowser)[u"openFrom"].toString());
    const auto output = std::make_shared<QString>();
    connect(runner, &ProcessRunner::output, page, [=](const QString &text) {
        if (output->isNull() && text.isEmpty())
            return;
        *output += text;
        const QStringList lines = output->split(u'\n');
        for (const QString &line : lines) {
            if (const QUrl url = findUrl(pattern, line); !url.isEmpty()) {
                QMetaObject::invokeMethod(page, "load", Q_ARG(QUrl, url));
                runner->disconnect(page);
                return;
            }
        }
        *output = lines.last();
    });
    const Command command = Command::parse({}, panel[u"command"].toString(), m_root);
    if (const QString error = runner->start(command.program, command.arguments, command.folder); !error.isEmpty()) {
        auto *label = new QLabel(error, page);
        label->setMargin(24);
        label->setAutoFillBackground(true);
        label->adjustSize();
        label->show();
    }
}

void SidePanel::programStarted(const QJsonObject &command)
{
    m_command = command;
    m_line.clear();
    m_links.clear();
}

void SidePanel::programOutput(const QString &text)
{
    QStringList lines = (m_line + text).split(u'\n');
    m_line = lines.takeLast().right(4000);
    for (const QString &line : std::as_const(lines)) {
        if (!line.contains(u"://"))
            continue;
        for (const QJsonObject &panel : panels()) {
            const QString id = panel[u"id"].toString();
            QString pattern = panel[u"openFrom"].toString();
            if (id == kBrowser && m_command.contains(u"preview")) // the command knows better
                pattern = m_command[u"preview"].toString();
            if (pattern.isEmpty() || panel.contains(u"command") || m_links.contains(id))
                continue;
            const QUrl url = findUrl(pattern, line);
            if (url.isEmpty())
                continue;
            m_links[id] = url;
            emit linkFound(id, panel[u"name"].toString(), url);
            if (id == kBrowser && hasBrowser())
                openUrl(id, url);
            break;
        }
    }
}

void SidePanel::fileSaved()
{
    if (QWidget *browser = page(kBrowser))
        QMetaObject::invokeMethod(browser, "fileSaved");
}
