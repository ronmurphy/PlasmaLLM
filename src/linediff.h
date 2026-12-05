#pragma once

#include <QList>
#include <QString>
#include <QVariantList>

// A small line-based diff (LCS over the changed middle of the file) used to
// render ACP "diff" tool-call content as hunks with context.
namespace LineDiff
{
struct Line {
    char op = ' '; // ' ' context, '+' added, '-' removed, '~' skipped unchanged lines
    int oldNo = 0; // 1-based, 0 when not applicable
    int newNo = 0;
    int skipped = 0; // for '~'
    QString text;
};

struct Result {
    QList<Line> lines;
    int added = 0;
    int removed = 0;
    bool truncated = false;
};

Result compute(const QString &oldText, const QString &newText, int context = 3, int maxLines = 3000);

// [{op, o, n, t, skipped}] for QML.
QVariantList toVariant(const Result &result);
}
