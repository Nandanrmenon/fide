#include "searchpanel.h"

#include "codeeditor.h"
#include "findbar.h"
#include "projectfiles.h"
#include "textfile.h"

#include <QDir>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr qsizetype kLimit = 5000;
constexpr qint64 kMaxFileSize = 2'000'000;
} // namespace

SearchPanel::SearchPanel(QWidget *parent)
    : QWidget(parent), m_query(new QLineEdit), m_replacement(new QLineEdit),
      m_case(makeSearchOption(QStringLiteral("Aa"), tr("Match case"))),
      m_word(makeSearchOption(QStringLiteral("\\b"), tr("Whole words"))),
      m_regex(makeSearchOption(QStringLiteral(".*"), tr("Regular expression"))),
      m_replaceButton(new QPushButton(tr("Replace All…"))), m_status(new QLabel), m_results(new QTreeWidget)
{
    m_query->setPlaceholderText(tr("Search in files"));
    m_query->setClearButtonEnabled(true);
    m_replacement->setPlaceholderText(tr("Replace with"));
    m_replaceButton->setEnabled(false);
    m_status->setWordWrap(true);
    m_results->setHeaderHidden(true);
    m_results->setFrameShape(QFrame::NoFrame);
    m_results->setIndentation(12);
    m_results->setUniformRowHeights(true);

    auto *options = new QHBoxLayout;
    options->addWidget(m_case);
    options->addWidget(m_word);
    options->addWidget(m_regex);
    options->addStretch();
    options->addWidget(m_replaceButton);
    auto *top = new QVBoxLayout;
    top->setContentsMargins(8, 8, 8, 4);
    top->addWidget(m_query);
    top->addWidget(m_replacement);
    top->addLayout(options);
    top->addWidget(m_status);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(top);
    layout->addWidget(m_results, 1);

    m_delay.setSingleShot(true);
    m_delay.setInterval(250);
    connect(&m_delay, &QTimer::timeout, this, &SearchPanel::start);
    connect(&m_step, &QTimer::timeout, this, &SearchPanel::searchSome);
    m_update.setSingleShot(true);
    m_update.setInterval(300);
    connect(&m_update, &QTimer::timeout, this, &SearchPanel::update);
    connect(m_query, &QLineEdit::textChanged, &m_delay, qOverload<>(&QTimer::start));
    connect(m_query, &QLineEdit::returnPressed, this, &SearchPanel::start);
    for (QToolButton *option : {m_case, m_word, m_regex})
        connect(option, &QToolButton::toggled, this, &SearchPanel::start);
    connect(m_replaceButton, &QPushButton::clicked, this, &SearchPanel::confirmReplace);
    const auto open = [this](const QTreeWidgetItem *item) {
        if (item->parent())
            emit matchActivated(item->parent()->data(0, Qt::UserRole).toString(),
                                item->data(0, Qt::UserRole).toPoint(), item->data(0, Qt::UserRole + 1).toInt());
    };
    connect(m_results, &QTreeWidget::itemClicked, this, open);
    connect(m_results, &QTreeWidget::itemActivated, this, open);
}

SearchPanel::~SearchPanel()
{
    qDeleteAll(m_fresh);
}

void SearchPanel::setRoot(const QString &path)
{
    m_root = path;
    m_query->clear();
    start();
}

void SearchPanel::activate(const QString &query)
{
    if (!query.isEmpty())
        m_query->setText(query);
    m_query->setFocus();
    m_query->selectAll();
}

QRegularExpression SearchPanel::regex() const
{
    return TextSearch::pattern(m_query->text(), {m_case->isChecked(), m_word->isChecked(), m_regex->isChecked()});
}

void SearchPanel::start()
{
    m_delay.stop();
    m_step.stop();
    m_again = false;
    m_changed.clear();
    m_allChanged = false;
    m_left.clear();
    qDeleteAll(std::exchange(m_fresh, {}));
    m_results->clear();
    m_found.clear();
    m_status->clear();
    m_replaceButton->setEnabled(false);
    m_next = 0;
    m_count = 0;
    if (m_root.isEmpty() || m_query->text().isEmpty())
        return;
    if (!regex().isValid()) {
        m_status->setText(tr("Invalid pattern: %1").arg(regex().errorString()));
        return;
    }
    m_files = projectFiles(m_root);
    m_step.start(0);
}

bool SearchPanel::readText(const QString &path, QString *text) const
{
    if (const CodeEditor *editor = editorFor ? editorFor(path) : nullptr) {
        *text = editor->text();
        return true;
    }
    if (QFileInfo(path).size() > kMaxFileSize)
        return false;
    TextFile file;
    QString error;
    if (!TextFile::load(path, &file, &error))
        return false;
    *text = file.text;
    return true;
}

void SearchPanel::searchSome()
{
    QElapsedTimer timer;
    timer.start();
    while (m_next < m_files.size() && m_count < kLimit && timer.elapsed() < 15) {
        const QString path = m_files[m_next++];
        qsizetype count = 0;
        QTreeWidgetItem *file = find(path, kLimit - m_count, &count);
        if (!file)
            continue;
        m_count += count;
        m_found << path;
        if (m_again) {
            m_fresh << file;
            continue;
        }
        m_results->addTopLevelItem(file);
        file->setExpanded(m_found.size() <= 50);
    }
    const bool done = m_next >= m_files.size() || m_count >= kLimit;
    if (done)
        m_step.stop();
    if (done && m_again)
        showFresh();
    if (!m_again)
        showStatus(done);
}

// The entry for a file with its matches, or null if there are none.
QTreeWidgetItem *SearchPanel::find(const QString &path, qsizetype limit, qsizetype *count) const
{
    QString text;
    if (!readText(path, &text))
        return nullptr;
    const QList<TextSearch::Match> matches = TextSearch::find(text, regex(), {}, false, limit);
    if (matches.isEmpty())
        return nullptr;
    *count = matches.size();
    auto *file = new QTreeWidgetItem({QStringLiteral("%1  (%2)").arg(QDir(m_root).relativeFilePath(path)).arg(matches.size())});
    file->setData(0, Qt::UserRole, path);
    file->setData(0, Qt::UserRole + 1, int(matches.size()));
    file->setToolTip(0, QDir::toNativeSeparators(path));
    for (const TextSearch::Match &m : matches) {
        // Start near the match, so it is visible in a long line.
        const QString shown = m.column > 40 ? u'…' + m.lineText.mid(m.column - 30, 200) : m.lineText.left(200).trimmed();
        auto *item = new QTreeWidgetItem(file, {QStringLiteral("%1: %2").arg(m.line + 1).arg(shown)});
        item->setData(0, Qt::UserRole, QPoint(m.column, m.line));
        item->setData(0, Qt::UserRole + 1, m.length);
    }
    return file;
}

// ---- Keeping the results up to date ----

void SearchPanel::fileChanged(const QString &path)
{
    if (m_root.isEmpty() || m_query->text().isEmpty() || path.isEmpty())
        return;
    m_changed << path;
    if (isVisible() && !m_update.isActive()) // also while the user keeps on typing
        m_update.start();
}

void SearchPanel::refresh()
{
    if (m_root.isEmpty() || m_query->text().isEmpty())
        return;
    m_allChanged = true;
    if (isVisible() && !m_update.isActive())
        m_update.start();
}

void SearchPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_allChanged || !m_changed.isEmpty())
        m_update.start();
}

void SearchPanel::update()
{
    if (m_query->text().isEmpty() || !regex().isValid())
        return;
    if (m_step.isActive() || m_delay.isActive()) { // after that search
        m_update.start();
        return;
    }
    // A file that is new may be one to search. Once there were too many matches, others are missing.
    const bool unknown = std::any_of(m_changed.cbegin(), m_changed.cend(), [this](const QString &path) { return !m_files.contains(path) && !m_left.contains(path) && path.startsWith(m_root + u'/'); });
    if (m_allChanged || m_count >= kLimit || unknown)
        return startAgain();
    for (const QString &path : std::exchange(m_changed, {})) {
        if (!m_files.contains(path))
            continue;
        qsizetype count = 0;
        QTreeWidgetItem *fresh = find(path, kLimit, &count);
        const qsizetype at = m_found.indexOf(path);
        if (at < 0 && !fresh)
            continue;
        const int scrolled = m_results->verticalScrollBar()->value();
        if (at < 0) {
            // In the order of the files.
            const qsizetype place = m_files.indexOf(path);
            const auto after = std::find_if(m_found.cbegin(), m_found.cend(), [&](const QString &other) { return m_files.indexOf(other) > place; });
            const qsizetype index = after - m_found.cbegin();
            m_found.insert(index, path);
            m_results->insertTopLevelItem(int(index), fresh);
            fresh->setExpanded(true);
        } else {
            const QTreeWidgetItem *current = m_results->currentItem();
            QTreeWidgetItem *old = m_results->topLevelItem(int(at));
            const int row = current && current->parent() == old ? old->indexOfChild(const_cast<QTreeWidgetItem *>(current)) : -1;
            const bool wasCurrent = current == old, expanded = old->isExpanded();
            m_count -= old->data(0, Qt::UserRole + 1).toInt();
            delete old;
            if (fresh) {
                m_results->insertTopLevelItem(int(at), fresh);
                fresh->setExpanded(expanded);
                if (row >= 0 || wasCurrent)
                    m_results->setCurrentItem(wasCurrent ? fresh : fresh->child(qMin(row, fresh->childCount() - 1)));
            } else {
                m_found.removeAt(at);
            }
        }
        m_count += count;
        m_results->verticalScrollBar()->setValue(scrolled);
    }
    showStatus(true);
}

void SearchPanel::startAgain()
{
    const QSet<QString> changed = std::exchange(m_changed, {});
    m_allChanged = false;
    m_again = true;
    m_found.clear();
    m_next = 0;
    m_count = 0;
    m_replaceButton->setEnabled(false); // what is shown may not be there any more
    m_files = projectFiles(m_root);
    for (const QString &path : changed)
        if (!m_files.contains(path))
            m_left << path;
    m_step.start(0);
}

void SearchPanel::showFresh()
{
    m_again = false;
    QSet<QString> folded, known;
    for (int i = 0; i < m_results->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *file = m_results->topLevelItem(i);
        known << file->data(0, Qt::UserRole).toString();
        if (!file->isExpanded())
            folded << file->data(0, Qt::UserRole).toString();
    }
    const QTreeWidgetItem *current = m_results->currentItem();
    const QTreeWidgetItem *parent = current ? current->parent() : nullptr;
    const QString path = current ? (parent ? parent : current)->data(0, Qt::UserRole).toString() : QString();
    const int row = parent ? parent->indexOfChild(const_cast<QTreeWidgetItem *>(current)) : -1;
    const int scrolled = m_results->verticalScrollBar()->value();
    m_results->clear();
    const QList<QTreeWidgetItem *> fresh = std::exchange(m_fresh, {});
    m_results->addTopLevelItems(fresh);
    for (qsizetype i = 0; i < fresh.size(); ++i) {
        const QString file = fresh[i]->data(0, Qt::UserRole).toString();
        fresh[i]->setExpanded(known.contains(file) ? !folded.contains(file) : i < 50);
        if (file == path)
            m_results->setCurrentItem(row < 0 ? fresh[i] : fresh[i]->child(qMin(row, fresh[i]->childCount() - 1)));
    }
    m_results->verticalScrollBar()->setValue(scrolled);
}

void SearchPanel::showStatus(bool done)
{
    const bool limited = m_count >= kLimit;
    if (m_count == 0)
        m_status->setText(done ? tr("No results") : tr("Searching…"));
    else
        m_status->setText(tr("%1 results in %2 files").arg(m_count).arg(m_found.size())
                          + (limited ? tr(". There are more; narrow the search to replace.") : done ? QString() : tr("…")));
    // With only part of the matches known, replacing would leave the job half done.
    m_replaceButton->setEnabled(done && m_count > 0 && !limited);
}

void SearchPanel::confirmReplace()
{
    const auto choice = QMessageBox::question(
        this, tr("Replace in Files"),
        tr("Replace %1 matches in %2 files with \"%3\"?\n\nOpen files stay unsaved, so you can undo the change there. "
           "Other files are changed on disk.")
            .arg(m_count).arg(m_found.size()).arg(m_replacement->text()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (choice != QMessageBox::Yes)
        return;
    const QStringList failed = replaceAll();
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Replace in Files"), tr("Could not change:\n%1").arg(failed.join(u'\n')));
}

QStringList SearchPanel::replaceAll()
{
    QStringList failed;
    const QRegularExpression pattern = regex();
    const QStringList files = m_found;
    for (const QString &path : files) {
        const auto matches = [&](const QString &text) {
            return TextSearch::find(text, pattern, m_replacement->text(), m_regex->isChecked());
        };
        if (CodeEditor *editor = editorFor ? editorFor(path) : nullptr) {
            editor->applyEdits(TextSearch::edits(matches(editor->text())));
            continue;
        }
        TextFile file;
        QString error;
        bool ok = TextFile::load(path, &file, &error);
        if (ok) {
            file.text = TextSearch::replaced(file.text, matches(file.text));
            ok = file.save(path, &error);
        }
        if (!ok)
            failed << QStringLiteral("%1: %2").arg(QDir(m_root).relativeFilePath(path), error);
    }
    emit filesChanged();
    start();
    return failed;
}
