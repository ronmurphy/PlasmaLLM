#include "linediff.h"

#include <QHash>
#include <QVariantMap>

#include <algorithm>
#include <vector>

using namespace Qt::StringLiterals;

namespace
{
QStringList splitLines(const QString &text)
{
    if (text.isEmpty()) {
        return {};
    }
    QStringList lines = text.split(u'\n');
    if (!lines.isEmpty() && lines.constLast().isEmpty()) {
        lines.removeLast(); // trailing newline
    }
    for (QString &line : lines) {
        if (line.endsWith(u'\r')) {
            line.chop(1);
        }
    }
    return lines;
}

struct Op {
    char op;
    int a; // index into old, -1 if none
    int b; // index into new, -1 if none
};

// Cells in the LCS table; above this we fall back to "replace the middle".
constexpr qint64 MaxLcsCells = 2'000'000;
}

namespace LineDiff
{
Result compute(const QString &oldText, const QString &newText, int context, int maxLines)
{
    const QStringList a = splitLines(oldText);
    const QStringList b = splitLines(newText);

    // Map lines to integer ids so the LCS compares ints.
    QHash<QString, int> ids;
    auto idOf = [&ids](const QString &line) {
        auto it = ids.constFind(line);
        if (it != ids.constEnd()) {
            return it.value();
        }
        const int id = int(ids.size());
        ids.insert(line, id);
        return id;
    };
    std::vector<int> ai(a.size()), bi(b.size());
    for (qsizetype i = 0; i < a.size(); ++i) {
        ai[i] = idOf(a[i]);
    }
    for (qsizetype i = 0; i < b.size(); ++i) {
        bi[i] = idOf(b[i]);
    }

    const int na = int(a.size());
    const int nb = int(b.size());
    int prefix = 0;
    while (prefix < na && prefix < nb && ai[prefix] == bi[prefix]) {
        ++prefix;
    }
    int suffix = 0;
    while (suffix < na - prefix && suffix < nb - prefix && ai[na - 1 - suffix] == bi[nb - 1 - suffix]) {
        ++suffix;
    }

    std::vector<Op> ops;
    ops.reserve(size_t(na + nb));
    for (int i = 0; i < prefix; ++i) {
        ops.push_back({' ', i, i});
    }

    const int n = na - prefix - suffix;
    const int m = nb - prefix - suffix;
    if (n > 0 && m > 0 && qint64(n + 1) * qint64(m + 1) <= MaxLcsCells) {
        std::vector<int> dp(size_t(n + 1) * size_t(m + 1), 0);
        auto at = [&dp, m](int i, int j) -> int & {
            return dp[size_t(i) * size_t(m + 1) + size_t(j)];
        };
        for (int i = n - 1; i >= 0; --i) {
            for (int j = m - 1; j >= 0; --j) {
                at(i, j) = ai[prefix + i] == bi[prefix + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
            }
        }
        int i = 0;
        int j = 0;
        while (i < n && j < m) {
            if (ai[prefix + i] == bi[prefix + j]) {
                ops.push_back({' ', prefix + i, prefix + j});
                ++i;
                ++j;
            } else if (at(i + 1, j) >= at(i, j + 1)) {
                ops.push_back({'-', prefix + i, -1});
                ++i;
            } else {
                ops.push_back({'+', -1, prefix + j});
                ++j;
            }
        }
        for (; i < n; ++i) {
            ops.push_back({'-', prefix + i, -1});
        }
        for (; j < m; ++j) {
            ops.push_back({'+', -1, prefix + j});
        }
    } else {
        for (int i = 0; i < n; ++i) {
            ops.push_back({'-', prefix + i, -1});
        }
        for (int j = 0; j < m; ++j) {
            ops.push_back({'+', -1, prefix + j});
        }
    }

    for (int k = 0; k < suffix; ++k) {
        ops.push_back({' ', na - suffix + k, nb - suffix + k});
    }

    // Keep changed lines plus `context` lines around them.
    const int total = int(ops.size());
    std::vector<bool> keep(size_t(total), false);
    for (int k = 0; k < total; ++k) {
        if (ops[k].op != ' ') {
            const int from = std::max(0, k - context);
            const int to = std::min(total - 1, k + context);
            for (int x = from; x <= to; ++x) {
                keep[x] = true;
            }
        }
    }

    Result result;
    int skipped = 0;
    auto flushSkipped = [&]() {
        if (skipped > 0) {
            Line gap;
            gap.op = '~';
            gap.skipped = skipped;
            result.lines.append(gap);
            skipped = 0;
        }
    };
    for (int k = 0; k < total; ++k) {
        const Op &op = ops[k];
        if (op.op == '+') {
            ++result.added;
        } else if (op.op == '-') {
            ++result.removed;
        }
        if (!keep[k]) {
            ++skipped;
            continue;
        }
        if (result.lines.size() >= maxLines) {
            result.truncated = true;
            continue; // keep counting added/removed
        }
        flushSkipped();
        Line line;
        line.op = op.op;
        line.oldNo = op.a >= 0 ? op.a + 1 : 0;
        line.newNo = op.b >= 0 ? op.b + 1 : 0;
        line.text = op.a >= 0 ? a[op.a] : b[op.b];
        result.lines.append(line);
    }
    if (!result.truncated) {
        flushSkipped();
    }
    return result;
}

QVariantList toVariant(const Result &result)
{
    QVariantList list;
    list.reserve(result.lines.size());
    for (const Line &line : result.lines) {
        QVariantMap map;
        map.insert(u"op"_s, QString(QChar::fromLatin1(line.op)));
        map.insert(u"o"_s, line.oldNo);
        map.insert(u"n"_s, line.newNo);
        map.insert(u"t"_s, line.text);
        if (line.op == '~') {
            map.insert(u"skipped"_s, line.skipped);
        }
        list.append(map);
    }
    return list;
}
}
