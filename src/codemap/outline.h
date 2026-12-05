// The outline of a file: its functions and types, or its headings.
//
// Ported from Kognit's outline.rs (docs/code-map.md). Found by reading the
// text a line at a time and looking at how each line starts (`fn name`,
// `class Name`, `## Heading`), which is quick, needs no parser per language,
// and is right for code laid out the usual way. It can miss a definition
// written unusually (split over lines, or made by a macro): the outline is a
// map for getting around, not a compiler's view.
//
// Used by the code map (codemap.h), which builds on it, and by the Viewer's
// outline.

#pragma once

#include <QList>
#include <QString>

namespace Outline
{

// One row of the outline.
struct Item {
    // 1-based line the row jumps to.
    int line = 0;
    // How far in the row is drawn: a method under its class, a ### under
    // its ##.
    int depth = 0;
    // What the row says: "fn load", "struct Tree", a heading's text.
    QString label;

    bool operator==(const Item &other) const
    {
        return line == other.line && depth == other.depth && label == other.label;
    }
    bool operator!=(const Item &other) const
    {
        return !(*this == other);
    }
};

// Whether an outline is made for this kind of file at all, by its
// extension (`path` may be a whole path or just a file name).
bool supported(const QString &path);

// For a kind of code (not Markdown or TOML, whose outlines are headings and
// tables), how a comment to the end of the line starts in it: "//", "#",
// "--" or "'". Empty for anything else. The code map reads only the files
// that have one.
QString codeComment(const QString &path);

// The outline of `text`, a file of the kind `path`'s extension says.
QList<Item> outline(const QString &path, const QString &text);

// The row the cursor is in: the last item at or above `line`, or -1.
int current(const QList<Item> &items, int line);

}
