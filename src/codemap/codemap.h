// A map of the project's code: what is defined where, and who uses it.
//
// Ported from Kognit's codemap.rs (docs/code-map.md). Made the simple way,
// with no compiler: every definition is found by how its line starts (the
// outline's scanner, outline.h), then each defined name is counted where it
// appears in the other code. That answers "who uses this?", "what does this
// file lean on?" and "what is never mentioned?" in one step, for every
// language the outline knows. It matches names, not meanings, and its
// answers say so.
//
// The agent's `code_map` tool asks it; the answers are plain text for the
// agent to read.

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <utility>

class CodeMap
{
public:
    // Reads the project's code under `root` and builds the map.
    static CodeMap build(const QString &root);
    // The map of a set of (path, text) files, as tests hand them in.
    static CodeMap of(const QList<std::pair<QString, QString>> &sources);
    // The map last built for `root`, built again only when a file has
    // changed since (their paths, sizes and times are compared).
    static std::shared_ptr<const CodeMap> shared(const QString &root);

    // Whether no definitions were found.
    bool isEmpty() const;
    // An overview: the files, what is defined most, what leans on what.
    QString summary() const;
    // Where `name` (or `Type.name`) is defined ("at src/lib.rs:120-188",
    // its first and last lines) and who uses it. When it isn't defined here
    // (or not by that type), `notFound` is added to the answer: the
    // project's other worktrees, where it may be (Git::otherWorktrees).
    // Under each place it's defined, when there are at most 5: its first
    // line of code, indented, a signature over several lines joined into
    // one, cut at 120 characters ("  pub fn grow(&mut self, by: u32) {").
    // After where it's defined: "Extended by (by name):" for a type
    // something extends (a class naming it among its bases, `impl Shape
    // for Circle`, a GDScript `extends`, a QML file built on it), and
    // "Overridden by (by name, …):" for a method those redefine. None of
    // these four is in Kognit.
    QString aboutName(const QString &name, const QString &notFound = QString()) const;
    // Only where `name` is defined and what extends or overrides it, by
    // name, or that nothing does: find_implementations' answer where no
    // language server answers it (GDScript, QML). Not in Kognit.
    QString aboutImplementations(const QString &name, const QString &notFound = QString()) const;

    // ---- A search's short answer (TASKLIST item 56). Not in Kognit. ----
    // Sent to an agent that searches again for a name the map defines.
    //
    // The code name a search's pattern asks for, or empty: a plain
    // identifier (of at least 3 characters when it has no owner), perhaps in `\b…\b` or `\<…\>`,
    // after an owner (`Store::save`, `Store.save`, `Store\.save`), after a
    // keyword (`fn save`, `def\s+save`, `class Store`) or before `(` or
    // `\(`. Empty for an alternation, a wildcard or anything else. The
    // search's own flags and quotes (`-w`, `-F`) are the caller's to strip.
    static QString searchedName(const QString &pattern);
    // Whether `name` (or `Owner::name`, `Owner.name`) is defined in the
    // map: a lookup, quick enough for the window's thread.
    bool defines(const QString &name) const;
    // Where a definition starts and ends (1-based lines).
    struct BriefPlace {
        QString rel;
        int line = 0;
        int lastLine = 0;
    };
    struct NameBrief {
        // One or two lines: "`saveStore` (def) is defined at
        // tests/mock_agent.py:96-120 and used 4 times in 2 files: a.py,
        // b.py. code_map name=saveStore gives the rest." Empty when the map
        // doesn't define it.
        QString text;
        // Where it's defined, and the files using it (the most uses first),
        // for the caller to compare with the search's own hits.
        QList<BriefPlace> defs;
        QStringList usedIn;
    };
    // The short answer for `name`: where it's defined and which files use
    // it, by name. It counts the uses as aboutName does (tens of ms on a big
    // project), so off the window's thread.
    NameBrief briefAboutName(const QString &name) const;
    // What the file `rel` defines (an outline with each definition's first
    // and last lines, "- lines 120-188: fn load", the last not in Kognit),
    // what it uses and who uses it; only the definitions from `fromLine` to
    // `toLine` when those are given (0 for either end).
    QString aboutFile(const QString &rel, int fromLine = 0, int toLine = 0) const;
    // The suspects for unused code, under the folder `under` (or all).
    QString unusedReport(const QString &under) const;

    // One definition the map found.
    struct Definition {
        QString rel;
        int line = 0;
        // "fn", "class", "function"… as written.
        QString keyword;
        QString name;
        // Why it counts as used without its name being written ("a test,
        // run by the test runner"), or empty.
        QString reachedBy;

        // For blast_radius (docs/blast-radius.md); not in Kognit.
        // A function, whose uses are calls, rather than a type, a module or
        // a signal.
        bool function = false;
        // Seen only in its own file: a QML id, or a function inside a
        // function.
        bool fileLocal = false;
        // The names of the type or class a method belongs to (`Tree` for a
        // function inside `impl Tree`), or empty for what stands alone.
        QStringList owners;
        // A function's signature, from its name to the `)` that closes the
        // first `(` after it, over at most 8 lines, without comments, each
        // run of spaces and line breaks made one space:
        // "load(const QString &path, int tries = 3)". Empty for what isn't a
        // function, and when it can't be read so.
        QString signature;
    };
    // Every definition, in file and line order.
    QList<Definition> definitions() const;
    // The suspects for unused code (what unusedReport lists), in file and
    // line order.
    QList<Definition> possiblyUnused() const;
    // The files nothing here imports (what unusedReport lists after the
    // suspects), in the order they were read.
    QStringList notImported() const;

    // For blast_radius (docs/blast-radius.md), which compares the map from a
    // turn's start with the one from its end. Not in Kognit.

    // The files read, in the order they were read.
    QStringList files() const;
    // A file's text as it was read, or a null string for a file not read.
    QString text(const QString &rel) const;
    // The project's Markdown files, in the order read, and the text of one
    // (a null string for one not read): for the docs that still name what a
    // turn removed. Up to 16 MiB of them.
    QStringList docs() const;
    QString docText(const QString &rel) const;
    // How many other files use something the file `rel` defines.
    int usedByFiles(const QString &rel) const;

    // Whether the map reads a file of this name: code, or a file that names
    // code (a Godot scene, a web page). Not Markdown, which is read only for
    // the scripts it names.
    static bool reads(const QString &rel);
    // The text the map reads from `bytes`, the contents of the file `rel`,
    // by build()'s rules: a file it reads, at most 8 MiB, UTF-8, and not
    // minified. Nothing for a file it would leave out. For the map of a git
    // commit (blast_radius's slice 4), whose files come from git.
    static std::optional<QString> readable(const QString &rel, const QByteArray &bytes);
    // Whether the map keeps a file of this name for docs(): Markdown. And the
    // text it keeps from `bytes`, at most 8 MiB.
    static bool readsDoc(const QString &rel);
    static std::optional<QString> readableDoc(const QString &rel, const QByteArray &bytes);

    // One place where a name is written in code.
    struct Written {
        QString rel;
        int line = 0;
        // The function the line is in, or empty outside any (a C++ header's
        // declarations are outside any).
        QString inside;
        // Followed by `(`, or handed on by name (`&Tree::load`): a call, as
        // the map counts calls.
        bool call = false;
        // In C or C++, a `(` with a type written before the name: `void
        // load(int x);` declares it (or `QFile file(path);` a variable).
        // `call` is set too, as a declaration reads like one; the map
        // counts it as no use.
        bool declares = false;
        // Only inside a string that holds nothing but the name, on this
        // line: `"load"`, `&"hit"`. A string with a space in it ("load the
        // file") is no use at all, so it isn't listed.
        bool named = false;
        // Straight after a `.`: `tree.load()`.
        bool dotted = false;
        // The type's name written just before it: `Tree` in `Tree::load`.
        QString qualifier;
        // The whole line, as written.
        QString code;
    };
    // Where `name` is written in the code, each line once (a call there
    // counts over a mention): not in comments, not in lists of imported
    // names, and not as a definition's own name. Found by reading rather
    // than counted, so it works for a name nothing defines any more.
    QList<Written> writtenAt(const QString &name) const;

    // One file named by another: an import, or a C or C++ include.
    struct Import {
        // As written: "./store.js", "app.models", "lsp/server.h".
        QString source;
        int line = 0;
        // The project's file it leads to (for a QML folder, the first file
        // in it), or empty: a package, or a path that leads to no file.
        QString target;
    };
    // What the file `rel` imports or includes: JavaScript and TypeScript,
    // components, Python, quoted C and C++ includes, QML's imports of a
    // file or folder, and the paths a Godot script, scene or project.godot
    // loads (`preload("res://enemy.gd")`). A Python guess that led nowhere (`from pkg import
    // mod`, where mod may be only a name) is left out.
    QList<Import> importsOf(const QString &rel) const;

    struct Data;

private:
    std::shared_ptr<const Data> d;
};
