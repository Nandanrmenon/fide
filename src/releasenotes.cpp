#include "releasenotes.h"

#include "settings.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QVersionNumber>

namespace {

QString changelog()
{
    QFile file(QStringLiteral(":/CHANGELOG.md"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

} // namespace

ReleaseNotes::ReleaseNotes(const QString &markdown, const QString &title, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(title);
    auto *text = new QTextBrowser;
    text->setOpenExternalLinks(true);
    text->setFrameShape(QFrame::NoFrame);
    text->document()->setDocumentMargin(16);
    text->setMarkdown(markdown);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(text, 1);
    layout->addWidget(buttons);
    resize(600, 480);
    buttons->button(QDialogButtonBox::Close)->setDefault(true);
    buttons->button(QDialogButtonBox::Close)->setFocus();
}

QString ReleaseNotes::between(const QString &changelog, const QString &after, const QString &upTo)
{
    static const QRegularExpression heading(QStringLiteral("^## (\\d+(?:\\.\\d+)+)\\s*$"), QRegularExpression::MultilineOption);
    const QVersionNumber first = QVersionNumber::fromString(after), last = QVersionNumber::fromString(upTo);
    QString out;
    qsizetype start = -1; // of the part that is wanted
    for (auto it = heading.globalMatch(changelog); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        if (start >= 0)
            out += changelog.sliced(start, match.capturedStart() - start);
        const QVersionNumber version = QVersionNumber::fromString(match.captured(1));
        start = version > first && version <= last ? match.capturedStart() : -1;
    }
    if (start >= 0)
        out += changelog.sliced(start);
    return out.trimmed();
}

QString ReleaseNotes::all()
{
    return between(changelog(), {}, QCoreApplication::applicationVersion());
}

QString ReleaseNotes::unseen()
{
    const QString key = QStringLiteral("notes"), own = QCoreApplication::applicationVersion();
    const QString last = Settings::pluginState()[key].toString();
    if (own.isEmpty() || last == own)
        return {};
    const bool used = !last.isEmpty() || !Settings::recentProjects().isEmpty();
    Settings::setPluginState(key, own);
    if (!used)
        return {}; // everything is new
    // Versions before 2.3 did not write down which one it was.
    return last.isEmpty() ? between(changelog(), {}, own).section(QStringLiteral("\n## "), 0, 0) : between(changelog(), last, own);
}
