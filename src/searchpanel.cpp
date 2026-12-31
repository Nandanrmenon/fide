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
    const QRegularExpression pattern = regex();
    const QDir root(m_root);
    while (m_next < m_files.size() && m_count < kLimit && timer.elapsed() < 15) {
        const QString path = m_files[m_next++];
        QString text;
        if (!readText(path, &text))
            continue;
        const QList<TextSearch::Match> matches = TextSearch::find(text, pattern, {}, false, kLimit - m_count);
        if (matches.isEmpty())
            continue;
        m_count += matches.size();
        m_found << path;
        auto *file = new QTreeWidgetItem(
            {QStringLiteral("%1  (%2)").arg(root.relativeFilePath(path)).arg(matches.size())});
        file->setData(0, Qt::UserRole, path);
        file->setToolTip(0, QDir::toNativeSeparators(path));
        for (const TextSearch::Match &m : matches) {
            // Start near the match, so it is visible in a long line.
            const QString shown = m.column > 40 ? u'…' + m.lineText.mid(m.column - 30, 200) : m.lineText.left(200).trimmed();
            auto *item = new QTreeWidgetItem(file, {QStringLiteral("%1: %2").arg(m.line + 1).arg(shown)});
            item->setData(0, Qt::UserRole, QPoint(m.column, m.line));
            item->setData(0, Qt::UserRole + 1, m.length);
        }
        m_results->addTopLevelItem(file);
        file->setExpanded(m_found.size() <= 50);
    }
    const bool done = m_next >= m_files.size() || m_count >= kLimit;
    if (done)
        m_step.stop();
    showStatus(done);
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
