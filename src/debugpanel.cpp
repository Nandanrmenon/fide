#include "debugpanel.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QSplitter>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum Role { Reference = Qt::UserRole, Container, Path, Line, Filter, Loaded };

QTreeWidget *makeTree(const QString &name)
{
    auto *tree = new QTreeWidget;
    tree->setObjectName(name);
    tree->setFrameShape(QFrame::NoFrame);
    tree->setUniformRowHeights(true);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    return tree;
}

QWidget *withTitle(const QString &title, QWidget *content, QWidget *extra = nullptr)
{
    auto *box = new QWidget;
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *label = new QLabel(title);
    label->setContentsMargins(8, 4, 8, 4);
    label->setForegroundRole(QPalette::PlaceholderText);
    layout->addWidget(label);
    if (extra)
        layout->addWidget(extra);
    layout->addWidget(content, 1);
    return box;
}

} // namespace

DebugPanel::DebugPanel(Debugger *debugger, const QList<QAction *> &actions, QWidget *parent)
    : QWidget(parent), m_debugger(debugger), m_status(new QLabel), m_threads(new QComboBox), m_frames(makeTree(QStringLiteral("frames"))),
      m_variables(makeTree(QStringLiteral("variables"))), m_breakpoints(makeTree(QStringLiteral("breakpoints"))), m_expression(new QLineEdit)
{
    auto *bar = new QToolBar;
    bar->setIconSize({16, 16});
    bar->addActions(actions);
    bar->addSeparator();
    m_status->setTextFormat(Qt::PlainText);
    bar->addWidget(m_status);

    m_frames->setHeaderHidden(true);
    m_frames->setRootIsDecorated(false);
    m_variables->setHeaderLabels({tr("Name"), tr("Value")});
    m_variables->header()->resizeSection(0, 220);
    m_variables->setContextMenuPolicy(Qt::CustomContextMenu);
    m_breakpoints->setHeaderHidden(true);
    m_breakpoints->setRootIsDecorated(false);
    m_breakpoints->setContextMenuPolicy(Qt::CustomContextMenu);
    m_expression->setObjectName(QStringLiteral("watch"));
    m_expression->setPlaceholderText(tr("Watch an expression"));
    m_expression->setClearButtonEnabled(true);

    auto *middle = new QWidget;
    auto *middleLayout = new QVBoxLayout(middle);
    middleLayout->setContentsMargins(0, 0, 0, 0);
    middleLayout->setSpacing(0);
    middleLayout->addWidget(m_variables, 1);
    middleLayout->addWidget(m_expression);
    auto *splitter = new QSplitter;
    splitter->addWidget(withTitle(tr("Call stack"), m_frames, m_threads));
    splitter->addWidget(withTitle(tr("Variables"), middle));
    splitter->addWidget(withTitle(tr("Breakpoints"), m_breakpoints));
    splitter->setSizes({300, 500, 250});
    splitter->setChildrenCollapsible(false);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(bar);
    layout->addWidget(splitter, 1);

    connect(debugger, &Debugger::stateChanged, this, &DebugPanel::showState);
    connect(debugger, &Debugger::frameChanged, this, [this] {
        showFrames();
        showVariables();
    });
    connect(debugger, &Debugger::breakpointsChanged, this, &DebugPanel::showBreakpoints);
    connect(debugger, &Debugger::filtersChanged, this, &DebugPanel::showBreakpoints);
    connect(m_threads, &QComboBox::activated, this, [this] { m_debugger->selectThread(m_threads->currentData().toInt()); });
    connect(m_frames, &QTreeWidget::currentItemChanged, this, [this](const QTreeWidgetItem *item) {
        if (item && !m_filling)
            m_debugger->selectFrame(m_frames->indexOfTopLevelItem(const_cast<QTreeWidgetItem *>(item)));
    });
    connect(m_expression, &QLineEdit::returnPressed, this, [this] {
        addWatch(m_expression->text());
        m_expression->clear();
    });

    connect(m_variables, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) {
        m_open << pathOf(item);
        load(item);
    });
    connect(m_variables, &QTreeWidget::itemCollapsed, this, [this](const QTreeWidgetItem *item) { m_open.remove(pathOf(item)); });
    connect(m_variables, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int column) {
        if (column == 1 && item->data(0, Container).toInt() && item->flags().testFlag(Qt::ItemIsEditable))
            m_variables->editItem(item, 1);
    });
    connect(m_variables, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
        if (m_filling || column != 1)
            return;
        const DebugVariable variable{item->text(0), {}, {}, 0, item->data(0, Container).toInt()};
        m_debugger->setVariable(variable, item->text(1), [this](bool ok, const QString &text) {
            showVariables(); // others may depend on it
            m_status->setText(ok ? QString() : text);
        });
    });
    connect(m_variables, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        QTreeWidgetItem *item = m_variables->itemAt(at);
        if (!item || item->parent() != m_watchItem || !m_watchItem)
            return;
        QMenu menu;
        menu.addAction(tr("Remove"), this, [this, item] {
            m_watches.removeOne(item->text(0));
            delete item;
        });
        menu.exec(m_variables->viewport()->mapToGlobal(at));
    });

    connect(m_breakpoints, &QTreeWidget::itemActivated, this, [this](const QTreeWidgetItem *item) {
        if (const QString path = item->data(0, Path).toString(); !path.isEmpty())
            emit locationRequested(path, {0, item->data(0, Line).toInt()});
    });
    connect(m_breakpoints, &QTreeWidget::itemChanged, this, [this](const QTreeWidgetItem *item) {
        if (m_filling)
            return;
        const bool on = item->checkState(0) == Qt::Checked;
        if (const QString filter = item->data(0, Filter).toString(); !filter.isEmpty())
            return m_debugger->setExceptionFilter(filter, on);
        const QString path = item->data(0, Path).toString();
        QList<Breakpoint> list = m_debugger->breakpoints().value(path);
        for (Breakpoint &breakpoint : list)
            if (breakpoint.line == item->data(0, Line).toInt())
                breakpoint.enabled = on;
        // Not now: this rebuilds the list that is telling about the change.
        QMetaObject::invokeMethod(m_debugger, [this, path, list] { m_debugger->setBreakpoints(path, list); }, Qt::QueuedConnection);
    });
    connect(m_breakpoints, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        const QTreeWidgetItem *item = m_breakpoints->itemAt(at);
        QMenu menu;
        if (item && !item->data(0, Path).toString().isEmpty())
            menu.addAction(tr("Remove"), this, [this, path = item->data(0, Path).toString(), line = item->data(0, Line).toInt()] {
                QList<Breakpoint> list = m_debugger->breakpoints().value(path);
                list.removeIf([line](const Breakpoint &breakpoint) { return breakpoint.line == line; });
                m_debugger->setBreakpoints(path, list);
            });
        menu.addAction(tr("Remove All Breakpoints"), this, [this] {
            const QStringList paths = m_debugger->breakpoints().keys();
            for (const QString &path : paths)
                m_debugger->setBreakpoints(path, {});
        })->setEnabled(!m_debugger->breakpoints().isEmpty());
        menu.exec(m_breakpoints->viewport()->mapToGlobal(at));
    });
    showState();
    showVariables();
}

void DebugPanel::showState()
{
    switch (m_debugger->state()) {
    case Debugger::Idle: m_status->setText(tr("Not debugging")); break;
    case Debugger::Starting: m_status->setText(tr("Starting…")); break;
    case Debugger::Running: m_status->setText(tr("Running")); break;
    case Debugger::Paused: m_status->setText(tr("Paused: %1").arg(m_debugger->reason().simplified().left(200))); break;
    }
    m_status->setToolTip(m_debugger->reason());
    if (m_debugger->state() == Debugger::Paused)
        return;
    m_threads->hide();
    m_filling = true;
    m_frames->clear();
    m_filling = false;
    if (!m_debugger->isActive()) {
        m_values.clear();
        showVariables();
    } else {
        m_variables->setEnabled(false); // the values are old ones now
    }
    showBreakpoints();
}

void DebugPanel::showFrames()
{
    m_filling = true;
    m_threads->clear();
    for (const DebugThread &thread : m_debugger->threads())
        m_threads->addItem(thread.name, thread.id);
    m_threads->setCurrentIndex(m_threads->findData(m_debugger->thread()));
    m_threads->setVisible(m_threads->count() > 1);
    m_frames->clear();
    for (const StackFrame &frame : m_debugger->frames()) {
        const QString place = frame.path.isEmpty() ? QString() : QStringLiteral("%1:%2").arg(QFileInfo(frame.path).fileName()).arg(frame.position.y() + 1);
        auto *item = new QTreeWidgetItem(m_frames, {place.isEmpty() ? frame.name : QStringLiteral("%1  —  %2").arg(frame.name, place)});
        item->setToolTip(0, frame.path.isEmpty() ? tr("Its source is not here") : QDir::toNativeSeparators(frame.path));
        if (frame.path.isEmpty() || !frame.path.startsWith(m_root + u'/'))
            item->setForeground(0, palette().placeholderText());
    }
    m_frames->setCurrentItem(m_frames->topLevelItem(m_debugger->frame()));
    m_filling = false;
}

QString DebugPanel::pathOf(const QTreeWidgetItem *item)
{
    QStringList names;
    for (; item; item = item->parent())
        names.prepend(item->text(0));
    return names.join(QChar(0x1f));
}

QTreeWidgetItem *DebugPanel::add(QTreeWidgetItem *parent, const DebugVariable &variable)
{
    m_filling = true;
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_variables);
    item->setText(0, variable.name);
    item->setText(1, variable.value.left(2000).replace(u'\n', u'⏎'));
    item->setToolTip(0, variable.type);
    item->setToolTip(1, variable.value.left(4000));
    item->setData(0, Reference, variable.reference);
    item->setData(0, Container, variable.container);
    if (variable.container)
        item->setFlags(item->flags() | Qt::ItemIsEditable);
    if (variable.reference)
        item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    if (parent) {
        const QString path = pathOf(item);
        if (const auto before = m_values.constFind(path); before != m_values.constEnd() && *before != variable.value) {
            QFont font = m_variables->font();
            font.setBold(true); // it changed in this step
            item->setFont(1, font);
        }
        m_values[path] = variable.value;
    }
    m_filling = false;
    return item;
}

void DebugPanel::load(QTreeWidgetItem *item)
{
    const int reference = item->data(0, Reference).toInt();
    if (!reference || item->data(0, Loaded).toBool())
        return;
    item->setData(0, Loaded, true);
    // Everything is thrown away when the program goes on, and then the answer is not wanted.
    m_debugger->variables(reference, [this, item](const QList<DebugVariable> &variables) {
        for (const DebugVariable &variable : variables) {
            QTreeWidgetItem *child = add(item, variable);
            if (variable.reference && m_open.contains(pathOf(child)))
                child->setExpanded(true);
        }
    });
}

void DebugPanel::showVariables()
{
    m_variables->setEnabled(true);
    m_filling = true;
    const QSet<QString> open = m_open; // clearing closes them
    m_variables->clear();
    m_open = open;
    m_watchItem = nullptr;
    m_filling = false;
    const auto addWatches = [this] {
        if (m_watches.isEmpty())
            return;
        m_watchItem = add(nullptr, {tr("Watches"), {}, {}, 0, 0});
        for (const QString &expression : std::as_const(m_watches)) {
            QTreeWidgetItem *item = add(m_watchItem, {expression, {}, {}, 0, 0});
            if (m_debugger->state() != Debugger::Paused)
                continue;
            m_values.remove(pathOf(item));
            m_debugger->evaluate(expression, QStringLiteral("watch"), [this, item](bool ok, const DebugVariable &value) {
                m_filling = true;
                item->setText(1, value.value.left(2000).replace(u'\n', u'⏎'));
                item->setToolTip(1, value.value);
                if (!ok)
                    item->setForeground(1, palette().placeholderText());
                item->setData(0, Reference, value.reference);
                if (value.reference)
                    item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
                m_filling = false;
                if (value.reference && m_open.contains(pathOf(item)))
                    item->setExpanded(true);
            });
        }
        m_watchItem->setExpanded(true);
    };
    if (m_debugger->state() != Debugger::Paused)
        return addWatches();
    m_debugger->scopes([this, addWatches](const QList<DebugVariable> &scopes) {
        addWatches();
        bool first = true;
        for (const DebugVariable &scope : scopes) {
            QTreeWidgetItem *item = add(nullptr, scope);
            item->setToolTip(0, {});
            if ((first && scope.type != u"registers") || scope.type == u"locals" || scope.type == u"arguments" || m_open.contains(pathOf(item)))
                item->setExpanded(true);
            first = false;
        }
    });
}

void DebugPanel::setWatches(const QStringList &watches)
{
    m_watches = watches;
    showVariables();
}

void DebugPanel::addWatch(const QString &expression)
{
    const QString text = expression.trimmed();
    if (text.isEmpty() || m_watches.contains(text))
        return;
    m_watches << text;
    showVariables();
}

void DebugPanel::showBreakpoints()
{
    m_filling = true;
    m_breakpoints->clear();
    for (const Debugger::ExceptionFilter &filter : m_debugger->exceptionFilters()) {
        auto *item = new QTreeWidgetItem(m_breakpoints, {filter.name});
        item->setCheckState(0, filter.on ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Filter, filter.id);
        item->setToolTip(0, tr("Stop at these errors"));
    }
    const auto &all = m_debugger->breakpoints();
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        for (const Breakpoint &breakpoint : it.value()) {
            QString text = QStringLiteral("%1:%2").arg(QFileInfo(it.key()).fileName()).arg(breakpoint.line + 1);
            if (!breakpoint.condition.isEmpty())
                text += tr("  if %1").arg(breakpoint.condition);
            if (!breakpoint.log.isEmpty())
                text += tr("  prints %1").arg(breakpoint.log);
            auto *item = new QTreeWidgetItem(m_breakpoints, {text});
            item->setCheckState(0, breakpoint.enabled ? Qt::Checked : Qt::Unchecked);
            item->setData(0, Path, it.key());
            item->setData(0, Line, breakpoint.line);
            item->setToolTip(0, QDir::toNativeSeparators(it.key()));
            if (!m_debugger->isVerified(it.key(), breakpoint.line))
                item->setForeground(0, palette().placeholderText());
        }
    }
    m_filling = false;
}
