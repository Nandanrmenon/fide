#include "linediff.h"

#include <QDateTime>
#include <QHash>

#include <algorithm>

namespace {
// Beyond that many differences the exact ones are not worth the time.
constexpr int kMaxSteps = 1500;
}

QList<LineChange> compareLines(const QStringList &before, const QStringList &now)
{
    qsizetype first = 0;
    const qsizetype shorter = qMin(before.size(), now.size());
    while (first < shorter && before[first] == now[first])
        ++first;
    qsizetype last = 0;
    while (last < shorter - first && before[before.size() - 1 - last] == now[now.size() - 1 - last])
        ++last;
    const int n = int(before.size() - first - last), m = int(now.size() - first - last), f = int(first);
    if (!n && !m)
        return {};
    const QList<LineChange> all = {{f, n, f, m}};
    if (!n || !m)
        return all;

    // Numbers are compared faster than text.
    QHash<QStringView, int> numbers;
    const auto number = [&](const QString &line) {
        const auto known = numbers.constFind(line);
        return known != numbers.constEnd() ? *known : *numbers.insert(line, int(numbers.size()));
    };
    QList<int> a(n), b(m);
    for (int i = 0; i < n; ++i)
        a[i] = number(before[f + i]);
    for (int i = 0; i < m; ++i)
        b[i] = number(now[f + i]);

    // Myers' algorithm: how far each diagonal gets with a number of steps.
    const int most = qMin(n + m, kMaxSteps);
    QList<int> reach(2 * most + 3, 0);
    QList<QList<int>> trace;
    const int zero = most + 1;
    int steps = -1;
    for (int d = 0; d <= most && steps < 0; ++d) {
        trace << reach.mid(zero - d - 1, 2 * d + 3);
        for (int k = -d; k <= d; k += 2) {
            int x = k == -d || (k != d && reach[zero + k - 1] < reach[zero + k + 1]) ? reach[zero + k + 1] : reach[zero + k - 1] + 1;
            while (x < n && x - k < m && a[x] == b[x - k])
                ++x;
            reach[zero + k] = x;
            if (x >= n && x - k >= m) {
                steps = d;
                break;
            }
        }
    }
    if (steps < 0)
        return all;

    // Back from the end, to find which lines were kept.
    QList<bool> removed(n, false), added(m, false);
    for (int d = steps, x = n, y = m; d > 0; --d) {
        const QList<int> &v = trace[d];
        const auto at = [&](int k) { return v[k + d + 1]; };
        const int k = x - y;
        const bool down = k == -d || (k != d && at(k - 1) < at(k + 1));
        const int from = down ? k + 1 : k - 1;
        const int px = at(from), py = px - from;
        if (down)
            added[py] = true;
        else
            removed[px] = true;
        x = px;
        y = py;
    }
    QList<LineChange> out;
    for (int x = 0, y = 0; x < n || y < m;) {
        if ((x >= n || !removed[x]) && (y >= m || !added[y])) {
            ++x;
            ++y;
            continue;
        }
        LineChange change{f + x, 0, f + y, 0};
        while ((x < n && removed[x]) || (y < m && added[y])) {
            if (x < n && removed[x]) {
                ++x;
                ++change.oldCount;
            } else {
                ++y;
                ++change.count;
            }
        }
        out << change;
    }
    return out;
}

int oldLine(const QList<LineChange> &changes, int line)
{
    int moved = 0;
    for (const LineChange &change : changes) {
        if (line < change.start)
            break;
        if (line < change.start + change.count)
            return -1;
        moved += change.oldCount - change.count;
    }
    return line + moved;
}

QList<BlameLine> BlameLine::parse(const QByteArray &output)
{
    QHash<QString, BlameLine> commits; // git tells about each of them only once
    QList<BlameLine> out;
    QString commit;
    for (const QByteArray &line : output.split('\n')) {
        if (line.startsWith('\t')) {
            out << commits.value(commit);
            commit.clear();
        } else if (commit.isEmpty()) {
            commit = QString::fromLatin1(line.left(line.indexOf(' ')));
            commits[commit].commit = commit;
        } else if (line.startsWith("author ")) {
            commits[commit].author = QString::fromUtf8(line.sliced(7));
        } else if (line.startsWith("author-time ")) {
            commits[commit].date = QDateTime::fromSecsSinceEpoch(line.sliced(12).toLongLong()).date();
        } else if (line.startsWith("summary ")) {
            commits[commit].summary = QString::fromUtf8(line.sliced(8));
        }
    }
    return out;
}

QStringList Conflict::kept(const QStringList &lines, Keep keep) const
{
    QStringList out;
    if (keep != Theirs)
        out << lines.mid(start + 1, (base < 0 ? middle : base) - start - 1);
    if (keep != Ours)
        out << lines.mid(middle + 1, end - middle - 1);
    return out;
}

QList<Conflict> Conflict::find(const QStringList &lines)
{
    const auto marks = [](const QString &line, QChar c) {
        return line.startsWith(QString(7, c)) && (line.size() == 7 || line[7] == u' ');
    };
    QList<Conflict> out;
    Conflict current{-1};
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines[i];
        if (line.isEmpty())
            continue;
        if (marks(line, u'<')) {
            current = {i, -1, -1, -1};
        } else if (current.start >= 0 && current.middle < 0 && marks(line, u'|')) {
            current.base = i;
        } else if (current.start >= 0 && current.middle < 0 && marks(line, u'=')) {
            current.middle = i;
        } else if (current.start >= 0 && current.middle >= 0 && marks(line, u'>')) {
            current.end = i;
            out << current;
            current = {-1};
        }
    }
    return out;
}
