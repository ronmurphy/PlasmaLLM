// `import` and `export` in JavaScript and TypeScript, Node's older `require`
// and `module.exports` (CommonJS), the `<script>` of Vue and Svelte
// components, and Python's `import` and `from … import`.
//
// Ported from Kognit's imports.rs (docs/code-map.md). A file written as a
// module says exactly what it takes from other files and what it offers
// them; the code map reads those statements so that, between such files, a
// use is counted only where the name was really brought in. Still a reader
// of text, not a parser: it knows the statements as they are normally
// written, at the left edge of a line.

#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <utility>

namespace Imports
{

// One `import` statement, one `export … from`, or one `import('…')`.
struct Import {
    // The file or package, as written: "./store.js", "lit".
    QString source;
    // The names brought in: what the other file calls each, and what this
    // file calls it (`load as fetchAll` is ("load", "fetchAll")). The other
    // file's default export goes by the name "default".
    QList<std::pair<QString, QString>> names;
    // Everything the other file exports, behind one name or none:
    // `import * as store`, `export * from`, `import('./store.js')`.
    bool whole = false;
    // `export … from`: handed on to whoever imports this file, and not used
    // here.
    bool reexport = false;
    // The project's file `source` names (its index in the code map), once
    // the map has looked it up. None for a package, or a path that leads to
    // no file that was read.
    std::optional<int> target;
    // A guess that may lead nowhere, and is then forgotten rather than
    // listed as a package: Python's `from pkg import mod` may take the file
    // pkg/mod.py or only a name defined in pkg.
    bool optional = false;
    // The line it starts on, 1-based, for saying where it is (blast_radius,
    // docs/blast-radius.md). Not compared below: it says where, not what.
    int line = 0;

    bool operator==(const Import &other) const
    {
        return source == other.source && names == other.names && whole == other.whole && reexport == other.reexport
            && target == other.target && optional == other.optional;
    }
};

// A variable a module exports: `export const origin = …`.
struct Value {
    // "const", "let" or "var".
    QString keyword;
    QString name;
    // 1-based.
    int line = 0;

    bool operator==(const Value &other) const
    {
        return keyword == other.keyword && name == other.name && line == other.line;
    }
};

// What one file's `import` and `export` statements say.
struct Module {
    // Whether the file has such statements at all. One without them is an
    // old-style script, whose functions are global: the import rule does
    // not apply to it.
    bool isModule = false;
    QList<Import> imports;
    // What the file exports: the name other files ask for, and the name it
    // has in this file. They differ in `export { a as b }` ("b", "a") and
    // `export default function load` ("default", "load"). The local name is
    // empty for a default export with no name of its own
    // (`export default { … }`).
    QList<std::pair<QString, QString>> exports;
    // The exported variables.
    QList<Value> values;
    // The lines (1-based, first and last) of the statements that only list
    // names: imports, `export { a, b }`, `export default a;`. A name written
    // there is not a use of it.
    QList<std::pair<int, int>> lists;

    // Whether `line` is inside a statement that only lists names.
    bool listsNamesAt(int line) const;
    // The names under which this file exports its own `local`.
    QStringList exportedAs(const QString &local) const;
    // Whether the default export is something with no name (an object or a
    // call written in place): its user reaches the file's functions through
    // the one name it gave the import, `api.load()`.
    bool defaultIsUnnamed() const;
};

// The imports and exports of a JavaScript or TypeScript file.
Module scan(const QString &text);

// A Vue or Svelte component's `<script>` part, with every other line left
// empty, so line numbers stay those of the file.
QString scriptPart(const QString &text);

// The imports of a Python file (`isModule` stays false: Python reaches code
// in ways text does not show, so they are ties between files only).
Module scanPython(const QString &text);

// The project's file that a JavaScript/TypeScript import's `source` leads
// to, written in the file `from` (paths relative to the project, with '/'):
// its index in `files` (path → index), or none for a package or a path that
// leads to no file there.
std::optional<int> resolve(const QString &from, const QString &source, const QHash<QString, int> &files);

// The same for a Python import (`pkg.mod`, `.mod`, `..pkg`).
std::optional<int> resolvePython(const QString &from, const QString &source, const QHash<QString, int> &files);

// Not in Kognit, for blast_radius (docs/blast-radius.md): which files a C,
// C++ or QML file names, so a deleted one still named is found. Only the
// files named, never the names: the code map's counting doesn't use them.

// A C or C++ file's quoted includes, `#include "server.h"`, each `whole`.
// `<…>` ones name the system's or a library's headers, so they're left out.
Module scanIncludes(const QString &text);

// A QML file's imports of a file or a folder: `import "utils.js" as Utils`,
// `import "components"`. A module (`import QtQuick`) names no file.
Module scanQmlImports(const QString &text);

// The project's file a quoted include leads to: the one beside the
// including file `from`, else the only file whose path ends with it (the
// include folders are set in the build files, which aren't read). None if
// there's no such file, or several. `byName` is the files' paths by their
// own name (fileNames), so a big project isn't searched whole each time.
std::optional<int> resolveInclude(const QString &from, const QString &source, const QHash<QString, int> &files,
                                  const QHash<QString, QStringList> &byName);
// The paths of `files` by their own name, the last part: "server.h".
QHash<QString, QStringList> fileNames(const QHash<QString, int> &files);

// The project's file a QML import leads to: the file it names, or for a
// folder, the first file read from inside it. None if there's neither.
std::optional<int> resolveQmlImport(const QString &from, const QString &source, const QHash<QString, int> &files);

// The files a Godot script, scene (`.tscn`, `.tres`) or project.godot
// loads by path: `"res://player.gd"` anywhere in the code (a scene's
// `ext_resource`, an autoload), and in a script also `preload("enemy.gd")`,
// `load(…)` and `extends "…"` from the script's own folder. Each `whole`.
// `script` says which: a script's comments start with `#`, the others' `;`.
Module scanGodotPaths(const QString &text, bool script);

// The source files a CMakeLists.txt lists (`agentblast.cpp`, `"../lsp/x.h"`),
// each `whole`: a deleted one still listed breaks the build. Comments (`#`)
// and paths built from variables are left out.
Module scanBuildSources(const QString &text);

// The project's file at `source`, from `from`'s own folder, or none.
std::optional<int> resolveBeside(const QString &from, const QString &source, const QHash<QString, int> &files);

// The project's file a Godot path leads to: `res://` from the folder of the
// nearest project.godot above `from` (else the top), any other from
// `from`'s own folder. None if there's no such file read.
std::optional<int> resolveGodotPath(const QString &from, const QString &source, const QHash<QString, int> &files);

}
