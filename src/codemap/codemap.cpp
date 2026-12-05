// See codemap.h. Ported from Kognit's codemap.rs (docs/code-map.md): the
// same answers, and its tests in tests/codemap_test.cpp.
//
// It matches names, not meanings, and its answers say so:
//
// - Two definitions with one name (`new`, `update`) cannot be told apart;
//   they are reported together.
// - "Possibly unused" means the name appears nowhere else in the files
//   read. Code reached some other way is left out of that list where the
//   way is known (tests, trait methods, an engine's callbacks, `main`), and
//   the list is a set of suspects either way, never a verdict.
//
// One tie between files is read, not guessed: in JavaScript and TypeScript
// written as modules (`import`/`export`, or CommonJS), a top-level name is
// counted in another file only where that file imports it (imports.h), and
// the files a file leans on are the ones it imports from. Python's imports
// and those of Vue and Svelte components are read too, but only as ties
// between files. Files that nothing imports are listed with the suspects.
//
// The map is read from the files on disk, which takes milliseconds for a
// project of ordinary size. CodeMap::shared keeps the last one and hands it
// out again for as long as no file has changed, so an answer is never stale
// and seldom waits.

#include "codemap.h"

#include "builtins.h"
#include "calledforyou.h"
#include "imports.h"
#include "outline.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>
#include <map>
#include <optional>

using namespace Qt::StringLiterals;

namespace
{

// Files larger than this are not read (generated code, data). Generous: a
// hand-written source file of 40,000 lines is a megabyte and a half, and
// leaving one out makes everything it uses look unused.
constexpr qint64 MaxFileBytes = 8 * 1024 * 1024;
// No more than this much text is read in all.
constexpr qint64 MaxTotalBytes = 40 * 1024 * 1024;
// And no more than this much Markdown is kept, for blast_radius's check of
// the docs (CodeMap::docs). Not in Kognit.
constexpr qint64 MaxDocBytes = 16 * 1024 * 1024;

// Files that are not code but name code: a Godot scene connects a signal to
// a function by its name, a web page calls a script's function. They are
// read for mentions only.
const QStringList MentionOnly = {
    u"tscn"_s, u"tres"_s, u"godot"_s, u"html"_s, u"htm"_s, u"xaml"_s, u"cshtml"_s, u"razor"_s, u"vbhtml"_s, u"aspx"_s, u"jsp"_s, u"erb"_s, u"vue"_s,
    u"svelte"_s,
    // Android's manifest and layouts name classes and click handlers.
    u"xml"_s,
};

// A CMake file listing the sources: read for the files it names only
// (blast_radius), never for names, so the map's counting is unchanged.
bool isBuildList(const QString &rel)
{
    return rel == u"CMakeLists.txt"_s || rel.endsWith(u"/CMakeLists.txt"_s);
}

// The family of languages a code file is in: code in one sees code in the
// same family, and in the families it works with (languageFriends). Empty
// for what isn't code, which may name anything. Not in Kognit, where a
// JavaScript `get` was credited with every GDScript and Python `.get()`.
QString languageOf(const QString &rel, const QString &comment)
{
    if (comment.isEmpty()) {
        return QString();
    }
    const qsizetype dot = rel.lastIndexOf(u'.');
    const QString ext = dot < 0 ? QString() : rel.mid(dot + 1).toLower();
    static const QHash<QString, QString> families = {
        {u"h"_s, u"c"_s},     {u"cpp"_s, u"c"_s},   {u"cc"_s, u"c"_s},      {u"cxx"_s, u"c"_s},     {u"hpp"_s, u"c"_s},     {u"hh"_s, u"c"_s},
        {u"mjs"_s, u"js"_s},  {u"cjs"_s, u"js"_s},  {u"ts"_s, u"js"_s},     {u"tsx"_s, u"js"_s},    {u"jsx"_s, u"js"_s},    {u"kt"_s, u"java"_s},
        {u"kts"_s, u"java"_s}, {u"vb"_s, u"cs"_s},  {u"bas"_s, u"cs"_s},    {u"cls"_s, u"cs"_s},    {u"frm"_s, u"cs"_s},    {u"bash"_s, u"sh"_s},
    };
    // Markdown's and TOML's headings may be named by anything.
    if (ext == u"md"_s || ext == u"markdown"_s || ext == u"toml"_s) {
        return QString();
    }
    return families.value(ext, ext);
}

// Whether code in the family `user` can use what code in `definer` defines.
bool languageFriends(const QString &definer, const QString &user)
{
    if (definer.isEmpty() || user.isEmpty() || definer == user) {
        return true;
    }
    const auto pair = [&](const QString &a, const QString &b) {
        return (definer == a && user == b) || (definer == b && user == a);
    };
    // QML's backends (C++, Python's PySide, Rust's cxx-qt) and its scripts;
    // Swift calls C; a PHP page calls JavaScript; Godot's C# and GDScript
    // call each other.
    return (definer == u"qml"_s && (user == u"c"_s || user == u"js"_s || user == u"py"_s || user == u"rs"_s))
        || (user == u"qml"_s && (definer == u"c"_s || definer == u"js"_s || definer == u"py"_s || definer == u"rs"_s))
        || pair(u"swift"_s, u"c"_s) || pair(u"php"_s, u"js"_s) || pair(u"gd"_s, u"cs"_s);
}

// Annotations, attributes and decorators that say something about the code
// itself and do not mean a framework calls it. Code under any other one is
// taken to be reached by whatever reads the annotation (a test runner, a web
// framework, a base class) and is not called unused.
const QStringList PlainAnnotations = {
    u"Composable"_s,      u"JvmStatic"_s,     u"JvmOverloads"_s,    u"JvmName"_s,         u"JvmField"_s,    u"Suppress"_s,     u"SuppressWarnings"_s,
    u"SuppressLint"_s,    u"Deprecated"_s,    u"Obsolete"_s,        u"Throws"_s,          u"Nullable"_s,    u"NonNull"_s,      u"NotNull"_s,
    u"OptIn"_s,           u"RequiresApi"_s,   u"TargetApi"_s,       u"VisibleForTesting"_s, u"Synchronized"_s, u"SafeVarargs"_s, u"FunctionalInterface"_s,
    u"MethodImpl"_s,      u"DebuggerStepThrough"_s, u"Serializable"_s, u"staticmethod"_s, u"classmethod"_s, u"property"_s,     u"abstractmethod"_s,
    u"cache"_s,           u"lru_cache"_s,     u"wraps"_s,           u"dataclass"_s,       u"discardableResult"_s, u"inlinable"_s, u"MainActor"_s,
    // Not in Kognit: Kotlin's field flags, and GDScript's `@onready`, a
    // variable the script fills in itself (once its node is ready).
    u"Volatile"_s,        u"Transient"_s,     u"onready"_s,
};

// Folders that hold someone else's code inside a project. Only names that
// mean nothing else: `lib` and `addons` are often the project's own.
const QStringList ThirdPartyFolders = {u"vendor"_s,           u"vendors"_s,  u"node_modules"_s, u"third_party"_s, u"third-party"_s,
                                       u"bower_components"_s, u"3rdparty"_s, u"thirdparty"_s}; // the last two not in Kognit

// Folders the walk skips when the project isn't a git repository.
const QStringList SkipDirs = {u"target"_s, u"node_modules"_s, u".git"_s, u"dist"_s, u"build"_s, u"__pycache__"_s};

// The objects a JavaScript function is hung on to make it global.
const QStringList GlobalObjects = {u"window"_s, u"globalThis"_s, u"self"_s, u"global"_s, u"exports"_s, u"module"_s};

// How many line numbers a file's row lists at most, in the text for the
// agent; and how many a report keeps.
constexpr int MaxLinesShown = 12;
constexpr int MaxLinesKept = 400;

// How many imported names a file's row lists at most.
constexpr int MaxNamesShown = 12;

// How far a name is followed from file to file through `export … from`.
constexpr int MaxHops = 8;

// What every answer ends with, so it is never mistaken for a compiler's.
const QString Caveat = u"(Found by matching names in the text, with no compiler: two things with one name are counted together, and a use is only seen where the name is written.)"_s;

// ---- Small text helpers ------------------------------------------------

// The lines of `text` as Rust's `lines()` gives them: split at '\n', a '\r'
// before it dropped, and no empty line after a final '\n'.
QList<QStringView> linesOf(QStringView text)
{
    QList<QStringView> lines;
    qsizetype start = 0;
    while (start < text.size()) {
        qsizetype end = text.indexOf(u'\n', start);
        if (end < 0) {
            end = text.size();
        }
        QStringView line = text.mid(start, end - start);
        if (line.endsWith(u'\r')) {
            line.chop(1);
        }
        lines.append(line);
        start = end + 1;
    }
    return lines;
}

QStringView trimStart(QStringView text)
{
    qsizetype i = 0;
    while (i < text.size() && text.at(i).isSpace()) {
        ++i;
    }
    return text.mid(i);
}

// "120-188" for a definition's lines, "120" for one that takes one line.
QString linesText(int first, int last)
{
    return last > first ? QString(QString::number(first) + u'-' + QString::number(last)) : QString::number(first);
}

// "1 use", "3 uses": a count with its word, plural when it should be.
QString plural(qint64 n, const QString &word)
{
    return n == 1 ? QString(u"1 "_s + word) : QString(QString::number(n) + u' ' + word + u's');
}

// The extension of a path, in lower case: "rs" for "src/main.rs".
QString extensionOf(const QString &rel)
{
    const qsizetype slash = rel.lastIndexOf(u'/');
    const qsizetype dot = rel.lastIndexOf(u'.');
    return dot > slash + 1 ? rel.mid(dot + 1).toLower() : QString();
}

// The file's own name, the last part of its path.
QString fileNameOf(const QString &rel)
{
    return rel.mid(rel.lastIndexOf(u'/') + 1);
}

bool isWordChar(QChar c)
{
    return c.isLetterOrNumber() || c == u'_';
}

// Whether `word` stands in `line` as a word of its own.
bool hasWord(QStringView line, QStringView word)
{
    qsizetype i = 0;
    while (i < line.size()) {
        if (!isWordChar(line.at(i))) {
            ++i;
            continue;
        }
        const qsizetype start = i;
        while (i < line.size() && isWordChar(line.at(i))) {
            ++i;
        }
        if (line.mid(start, i - start) == word) {
            return true;
        }
    }
    return false;
}

// Whether the file at `rel` is inside a folder called `folder`, at any depth.
bool inFolder(const QString &rel, const QString &folder)
{
    QStringList parts = rel.split(u'/');
    parts.removeLast(); // the file's own name
    return parts.contains(folder);
}

// Whether a file is someone else's code kept inside the project.
bool isThirdParty(const QString &rel)
{
    return std::any_of(ThirdPartyFolders.cbegin(), ThirdPartyFolders.cend(), [&](const QString &folder) {
        return inFolder(rel, folder);
    });
}

// Whether a file is in a folder of tests: `tests/`, Gradle's `src/test/`
// and `src/androidTest/` (the last not in Kognit).
bool inTestFolder(const QString &rel)
{
    for (const QString &folder : {u"test"_s, u"tests"_s, u"__tests__"_s, u"spec"_s, u"__mocks__"_s, u"androidTest"_s}) {
        if (inFolder(rel, folder)) {
            return true;
        }
    }
    return false;
}

// Whether a file is one no other file is expected to import: a test
// (`tests/`, `test_x.py`, `x.test.ts`), a Python package's own files, a
// TypeScript declaration file.
bool isLeftOut(const QString &rel)
{
    const QString name = fileNameOf(rel);
    if (inTestFolder(rel)) {
        return true;
    }
    return name.startsWith(u"test_"_s) || name.endsWith(u"_test.py"_s) || name.contains(u".test."_s) || name.contains(u".spec."_s)
        || name.endsWith(u".d.ts"_s) || name == u"__init__.py"_s || name == u"__main__.py"_s || name == u"conftest.py"_s;
}

// Whether a file holds tests, by its folder (inTestFolder) or its name
// (`test_x.py`, `x_test.cpp`, `x.test.ts`, `TreeTest.kt`). Its strings are
// a test's data (code for a code reader, the expected output), not uses.
// Not in Kognit.
bool isTestFile(const QString &rel)
{
    const QString name = fileNameOf(rel);
    const QString stem = name.left(name.indexOf(u'.'));
    return inTestFolder(rel) || name.startsWith(u"test_"_s) || stem.endsWith(u"_test"_s) || name.contains(u".test."_s) || name.contains(u".spec."_s)
        || stem.endsWith(u"Test"_s) || stem.endsWith(u"Tests"_s);
}

// Whether a file is JavaScript or TypeScript.
bool isScript(const QString &rel)
{
    for (const QString &ext : {u".js"_s, u".mjs"_s, u".cjs"_s, u".ts"_s, u".tsx"_s, u".jsx"_s, u".mts"_s, u".cts"_s}) {
        if (rel.endsWith(ext)) {
            return true;
        }
    }
    return false;
}

// How far a line is indented, in columns (a tab counts as four).
int indentOf(QStringView line)
{
    int columns = 0;
    for (const QChar c : line) {
        if (!c.isSpace()) {
            break;
        }
        columns += c == u'\t' ? 4 : 1;
    }
    return columns;
}

// Whether a line's indentation says where a block ends. Blank lines,
// comments, and lines that only close or carry on what is above them (`}`,
// `) -> u32 {`, `where`, a `#` directive) do not.
bool countsForIndentation(QStringView line, const QString &comment)
{
    const QStringView text = trimStart(line);
    if (text.isEmpty() || (!comment.isEmpty() && text.startsWith(comment))) {
        return false;
    }
    const QChar first = text.at(0);
    return !(first == u'}' || first == u')' || first == u']' || first == u'{' || first == u'#' || first == u'*' || text.startsWith(u"/*")
             || text.startsWith(u"where") || text.startsWith(u"end"));
}

// Whether `line` holds nothing but annotations (`@Override`, `@export_range(0,
// 10)`, `@Foo(` going on below), and perhaps a comment: no code of its own,
// so it is about the line under it.
bool annotationsOnly(QStringView line)
{
    while (line.startsWith(u'@')) {
        qsizetype at = 1;
        while (at < line.size() && (line.at(at).isLetterOrNumber() || line.at(at) == u'_' || line.at(at) == u'.')) {
            ++at;
        }
        if (at < line.size() && line.at(at) == u'(') {
            int depth = 0;
            for (; at < line.size(); ++at) {
                depth += line.at(at) == u'(' ? 1 : line.at(at) == u')' ? -1 : 0;
                if (depth == 0) {
                    ++at;
                    break;
                }
            }
        }
        line = trimStart(line.mid(at));
    }
    return line.isEmpty() || line.startsWith(u"//") || line.startsWith(u'#');
}

// Whether `line` starts with an annotation (`@Name`, `[Name(…)]`) that means
// something may call the code under it: any but the plain ones.
bool callsByAnnotation(QStringView line)
{
    line = trimStart(line);
    if (!line.startsWith(u'@') && !line.startsWith(u'[')) {
        return false;
    }
    QStringView rest = line.mid(1);
    // The annotation's name: up to `(`, `]`, a space; its last part
    // (`functools.wraps` is `wraps`).
    qsizetype end = 0;
    while (end < rest.size() && (rest.at(end).isLetterOrNumber() || rest.at(end) == u'_' || rest.at(end) == u'.')) {
        ++end;
    }
    QStringView name = rest.left(end);
    name = name.mid(name.lastIndexOf(u'.') + 1);
    return !name.isEmpty() && !PlainAnnotations.contains(name.toString());
}

// Whether a file is minified: a library squeezed onto a few very long lines,
// with one-letter names. It is someone else's code, and its `function w`
// would otherwise top every list.
bool isMinified(const QString &rel, const QString &text)
{
    if (rel.contains(u".min."_s)) {
        return true;
    }
    const QList<QStringView> lines = linesOf(text);
    for (qsizetype i = 0; i < lines.size() && i < 50; ++i) {
        // Kognit counts bytes; UTF-16 units are close enough for this.
        if (lines.at(i).size() > 5000) {
            return true;
        }
    }
    return false;
}

// Whether a file is written by a tool, not by hand: a form designer's half
// of a form (`Form1.Designer.vb`), generated resources and settings (Visual
// Basic's `My Project/`), `*.g.cs`, `*.generated.*`.
bool isGenerated(const QString &rel)
{
    const QString lower = rel.toLower();
    return lower.contains(u".designer."_s) || lower.contains(u".generated."_s) || lower.contains(u".g."_s) || lower.startsWith(u"my project/"_s)
        || lower.contains(u"/my project/"_s);
}

// Whether a file says at its top that a tool wrote it: Go's `// Code
// generated … DO NOT EDIT.`, `@generated`, or "GENERATED by … / Do not
// edit" over two lines. Only comments in the first ten lines count, so the
// tool itself, which writes such a header further down, isn't taken for its
// output. Not in Kognit.
bool saysGenerated(const QString &text)
{
    QString header;
    const QList<QStringView> lines = linesOf(text);
    for (qsizetype i = 0; i < lines.size() && i < 10; ++i) {
        const QStringView line = trimStart(lines.at(i));
        if (line.startsWith(u"//") || line.startsWith(u'#') || line.startsWith(u"/*") || line.startsWith(u'*') || line.startsWith(u"--")
            || line.startsWith(u"<!--") || line.startsWith(u';')) {
            header.append(line.toString().toLower()).append(u'\n');
        }
    }
    return header.contains(u"@generated"_s)
        || (header.contains(u"generated"_s)
            && (header.contains(u"do not edit"_s) || header.contains(u"don't edit"_s) || header.contains(u"do not modify"_s)));
}

// `area_map` as `AreaMap`: how a script's file name is usually written
// as a class or autoload name.
QString pascalCase(const QString &snake)
{
    QString out;
    for (const QString &part : snake.split(u'_', Qt::SkipEmptyParts)) {
        out += part.left(1).toUpper() + part.mid(1);
    }
    return out;
}

// The type an `impl` block is for, from its header: `Tree` for
// `<T: Debug> Tree<T>` and for `fmt::Display for Tree`.
QString implType(QStringView header)
{
    // The type is what follows ` for `, if a trait is being implemented.
    const qsizetype forAt = header.lastIndexOf(u" for ");
    QStringView rest = (forAt >= 0 ? header.mid(forAt + 5) : header).trimmed();
    // Skip the `impl`'s own type parameters, `<T: Bound<U>>`.
    if (rest.startsWith(u'<')) {
        int depth = 0;
        qsizetype end = -1;
        for (qsizetype i = 0; i < rest.size(); ++i) {
            if (rest.at(i) == u'<') {
                ++depth;
            } else if (rest.at(i) == u'>') {
                --depth;
            }
            if (depth == 0) {
                end = i;
                break;
            }
        }
        if (end < 0) {
            return {};
        }
        rest = trimStart(rest.mid(end + 1));
    }
    // The path up to its own parameters, then its last part.
    qsizetype end = 0;
    while (end < rest.size() && (rest.at(end).isLetterOrNumber() || rest.at(end) == u'_' || rest.at(end) == u':')) {
        ++end;
    }
    QStringView path = rest.left(end);
    const qsizetype colons = path.lastIndexOf(u"::");
    const QStringView name = colons >= 0 ? path.mid(colons + 2) : path;
    return name.toString();
}

// `line` without its comment, if `marker` starts one. `//` after a `:` is
// left alone (an address, `https://…`).
QStringView withoutComment(QStringView line, const QString &marker)
{
    if (marker.isEmpty()) {
        return line;
    }
    qsizetype from = 0;
    while (true) {
        const qsizetype at = line.indexOf(marker, from);
        if (at < 0) {
            return line;
        }
        const std::optional<QChar> before = at > 0 ? std::optional<QChar>(line.at(at - 1)) : std::nullopt;
        bool real = false;
        if (marker == u"//"_s) {
            real = before != QChar(u':');
        } else if (marker == u"--"_s) {
            real = true; // Lua's `--`
        } else {
            // `#`, and Visual Basic's `'`: only at the start of the line or
            // after a space (not `"#fff"`, `$#`, or `it's` in a string), and
            // not Rust's `#[attribute]`.
            real = (!before || before->isSpace()) && !line.mid(at).startsWith(u"#[");
        }
        if (real) {
            return line.left(at);
        }
        from = at + marker.size();
    }
}

// ---- How a use is written ----------------------------------------------

// How a use of a definition looks in the text. Telling these apart is what
// keeps a project's own `push` from being credited with every
// `list.push(x)` of the standard library.
enum class Form {
    // A function that stands alone: `name(…)` or `module::name(…)`, but not
    // `value.name(…)`, which is a method of something else.
    PlainCall,
    // A method, or a GDScript function (a script is a class, so its
    // functions are called both ways): any call, `name(…)` or `.name(…)`.
    AnyCall,
    // A Rust macro: `name!(…)`.
    Macro,
    // A module: `name::…`.
    Path,
    // A type, class or signal: the name anywhere.
    Mention,
    // A variable a module exports: the name anywhere but after a `.`
    // (`state`, not `this.state`).
    Value,
    // A GDScript variable or constant: the name anywhere but before a `(`.
    // GDScript calls a Callable held in a variable with `.call()`, so
    // `map(…)` is Array's `map`, not the script's `var map`. Not in Kognit.
    Variable,
    // A Kotlin extension property (`val ChatState.activity`): only after a
    // `.`, `state.activity`, never a parameter or another class's field of
    // that name. Not in Kognit.
    Member,
};

// What comes after a word in the text.
enum class Follow {
    // `(`, or `::<` (a call with its types written out).
    Call,
    // `!`, as in `name!(…)`.
    Macro,
    // `::`.
    Path,
    Other,
    // Inside a string that holds only a name (`"player"`): named, as
    // Other, not called. Told apart for blast_radius's writtenAt.
    Named,
    // `(` after the name, in C or C++, with a type written before it: `void
    // load(int x);` declares the function (or `QFile file(path);` a
    // variable), calling nothing. No use, though it keeps the name off the
    // unused list (Count::aside, setAside: countWords and linesWith pass it
    // by, and it is no Call for a function's form). Not in Kognit.
    Declared,
};

// Whether a word written this way is a use of this form: `dotted` says it
// came straight after a `.`.
bool formMatches(Form form, bool dotted, Follow follow)
{
    switch (form) {
    case Form::PlainCall:
        return !dotted && follow == Follow::Call;
    case Form::AnyCall:
        return follow == Follow::Call;
    case Form::Macro:
        return follow == Follow::Macro;
    case Form::Path:
        return follow == Follow::Path;
    case Form::Mention:
        return true;
    case Form::Value:
        return !dotted;
    case Form::Variable:
        return follow != Follow::Call;
    case Form::Member:
        return dotted;
    }
    return false;
}

// The form of a use through a name for the whole module, `store.load(…)`
// after `import * as store`: the `.` is then part of the use.
Form throughAName(Form form)
{
    switch (form) {
    case Form::PlainCall:
        return Form::AnyCall;
    case Form::Value:
        return Form::Mention;
    default:
        return form;
    }
}

// How often a name appears in one file, by how it is written.
struct Count {
    // Every appearance of the word.
    quint32 mentions = 0;
    // Those not straight after a `.`.
    quint32 plainMentions = 0;
    // `name(…)` not after a `.`, and after one.
    quint32 plainCalls = 0;
    quint32 dotCalls = 0;
    // `name!…` and `name::…`.
    quint32 macros = 0;
    quint32 paths = 0;
    // Appearances that are no use but say the name is meant: a C or C++
    // declaration (`void load(int x);`), a name in a test's string. Not in
    // `mentions`; they only keep it off the unused list, as a declaration
    // with `override` must. Not in Kognit.
    quint32 aside = 0;
    // Those inside a string that holds only the name (`"replaying"`), as
    // C++ names a Q_PROPERTY (`property("replaying")`). Not in Kognit.
    quint32 named = 0;

    // The appearances that are uses of a definition of this form.
    quint32 of(Form form) const
    {
        switch (form) {
        case Form::PlainCall:
            return plainCalls;
        case Form::AnyCall:
            return plainCalls + dotCalls;
        case Form::Macro:
            return macros;
        case Form::Path:
            return paths;
        case Form::Mention:
            return mentions;
        case Form::Value:
            return plainMentions;
        case Form::Variable:
            return mentions - plainCalls - dotCalls;
        case Form::Member:
            return mentions - plainMentions;
        }
        return 0;
    }

    // Every appearance of the name that could be a definition of this form
    // being called, passed along or named: for a function or a variable that
    // stands alone, an appearance after a `.` is not one (`list.push(x)` says
    // nothing about the project's own `push`).
    quint32 naming(Form form) const
    {
        if (form == Form::Variable || form == Form::Member) {
            return of(form);
        }
        return form == Form::PlainCall || form == Form::Value ? plainMentions : mentions;
    }
};

// What a character of a file's text is, for counting the words there (in
// Lexed's marks). Not in Kognit, which read strings and block comments as
// code.
enum : char {
    Code,
    // Inside a string that holds one name (`"player"`, `&"on"`,
    // `"res://ui/menu.gd"`): named, as code that builds names at run time
    // writes them, but never called.
    Named,
    // Inside a string that holds a space: a sentence ("refused when chosen
    // (%s)"), whose words are no uses at all.
    Prose,
};

// A file's text ready for counting its words: comments blanked out (line
// breaks kept), and what each character is (empty when all of it is code).
struct Lexed {
    QString text;
    QByteArray marks;
};

// If the `"` at `at` in `code` opens a raw string (in the language family
// `language`), what closes it: `"##` for Rust's `r##"`, `)x"` for C++'s
// `R"x(`. Else empty. Not in Kognit.
QString rawStringEnd(const QString &code, qsizetype at, const QString &language)
{
    // Whether the prefix ending just before `end` stands alone (not the end
    // of a longer word), perhaps after one of `before`.
    const auto alone = [&](qsizetype end, std::initializer_list<QStringView> before) {
        if (end <= 0 || !isWordChar(code.at(end - 1))) {
            return true;
        }
        for (const QStringView word : before) {
            const qsizetype start = end - word.size();
            if (start >= 0 && QStringView(code).mid(start, word.size()) == word && (start == 0 || !isWordChar(code.at(start - 1)))) {
                return true;
            }
        }
        return false;
    };
    if (language == u"rs"_s) {
        qsizetype hashes = at;
        while (hashes > 0 && code.at(hashes - 1) == u'#') {
            --hashes;
        }
        if (hashes > 0 && code.at(hashes - 1) == u'r' && alone(hashes - 1, {u"b"})) {
            return QString(u'"' + QString(at - hashes, u'#'));
        }
        return {};
    }
    if (language == u"c"_s && at > 0 && code.at(at - 1) == u'R' && alone(at - 1, {u"u8", u"u", u"U", u"L"})) {
        // The delimiter: at most 16 characters before the `(`.
        const qsizetype paren = code.indexOf(u'(', at + 1);
        if (paren < 0 || paren - at - 1 > 16) {
            return {};
        }
        const QStringView delimiter = QStringView(code).mid(at + 1, paren - at - 1);
        if (std::any_of(delimiter.cbegin(), delimiter.cend(), [](QChar c) {
                return c.isSpace() || c == u'\\' || c == u'"' || c == u')';
            })) {
            return {};
        }
        return QString(u')' + delimiter.toString() + u'"');
    }
    return {};
}

// Reads `text` (of a file in the language family `language`) for its
// comments and strings, for the languages that write comments `//` and
// `/* … */`, and for Python and GDScript (`#`). Block comments (KDoc's and
// Javadoc's `/** … */` too) are prose, and "the reader (see [load])" is no
// call. Strings are stepped over, so the `//` in `"https://…"` starts no
// comment, and a `#` in a GDScript string none either (Kognit cut the line
// at both). What is inside `${…}`, Swift's `\(…)` and a Python f-string's
// `{…}` is code again. A `/*` after a `\` (in a regular expression) opens
// nothing, and a comment or a string over several lines that never closes
// is taken for a misreading and left as code.
Lexed lex(const QString &text, const QString &language)
{
    const bool hashes = language == u"py"_s || language == u"gd"_s;
    // Where `'` quotes a string, not a character (`'x'`) or nothing (Rust's
    // `'a`, C++'s `1'000`).
    const bool singleStrings = hashes || language == u"js"_s || language == u"qml"_s || language == u"php"_s || language == u"dart"_s;
    const bool backtickStrings = language == u"js"_s || language == u"qml"_s || language == u"go"_s;
    const bool tripleStrings = hashes || language == u"java"_s || language == u"swift"_s;
    Lexed out{text, QByteArray()};
    if (!text.contains(u'"') && !text.contains(u'\'') && !text.contains(u'`') && !text.contains(hashes ? u'#' : u'/')) {
        return out;
    }
    out.marks.fill(Code, text.size());
    QString &code = out.text;
    const qsizetype size = code.size();
    const auto at = [&](qsizetype i) {
        return i < size ? code.at(i) : QChar();
    };
    for (qsizetype i = 0; i < size; ++i) {
        const QChar c = code.at(i);
        // A comment: blanked to the line's end, or to its `*/`.
        if ((hashes && c == u'#') || (!hashes && c == u'/' && at(i + 1) == u'/' && (i == 0 || code.at(i - 1) != u':'))) {
            while (i < size && code.at(i) != u'\n') {
                code[i++] = u' ';
            }
            continue;
        }
        if (!hashes && c == u'/' && at(i + 1) == u'*' && (i == 0 || code.at(i - 1) != u'\\')) {
            const qsizetype close = code.indexOf(u"*/", i + 2);
            if (close < 0) {
                continue; // never closed: a misreading
            }
            for (qsizetype k = i; k < close + 2; ++k) {
                if (code.at(k) != u'\n') {
                    code[k] = u' ';
                }
            }
            i = close + 1;
            continue;
        }
        // A character, not a string: `'x'`, `'\n'`.
        if (c == u'\'' && !singleStrings) {
            if (at(i + 1) == u'\\') {
                const qsizetype close = code.indexOf(u'\'', i + 2);
                if (close > 0 && close - i < 12) {
                    i = close;
                }
            } else if (at(i + 2) == u'\'') {
                i += 2;
            }
            continue;
        }
        const bool quoteChar = c == u'"' || (c == u'\'' && singleStrings) || (c == u'`' && backtickStrings);
        if (!quoteChar) {
            continue;
        }
        // A raw string, over any number of lines and with no escapes: Rust's
        // `r#"…"#` (and `br"…"`), C++'s `R"x(…)x"` (and `uR"(…)"`), which
        // tests fill with code and JSON. Not in Kognit.
        if (const QString closing = rawStringEnd(code, i, language); !closing.isEmpty()) {
            const qsizetype close = code.indexOf(closing, i + 1);
            if (close > 0) {
                const qsizetype last = close + closing.size() - 1; // its closing `"` (Rust's: then its `#`s)
                const qsizetype quote = language == u"rs"_s ? close : last;
                bool spaced = false;
                for (qsizetype k = i + 1; k < quote; ++k) {
                    spaced = spaced || code.at(k).isSpace();
                    out.marks[k] = Named;
                }
                if (spaced) {
                    for (qsizetype k = i + 1; k < quote; ++k) {
                        out.marks[k] = Prose;
                    }
                }
                i = last;
                continue;
            }
            // Never closed: read on as a plain string.
        }
        // A string: find its end, mark what is inside. Rust's run on over
        // lines, as Python's triple-quoted ones do (not in Kognit).
        const bool triple = tripleStrings && (c == u'"' || c == u'\'') && at(i + 1) == c && at(i + 2) == c;
        const bool multiLine = triple || c == u'`' || (c == u'"' && language == u"rs"_s);
        // Python's f"…{x}…": braces are code. (`rf"`, `fr"` too.)
        const bool fString = language == u"py"_s && i > 0 && (code.at(i - 1) == u'f' || code.at(i - 1) == u'F')
            && (i < 2 || !code.at(i - 2).isLetterOrNumber() || code.at(i - 2).toLower() == u'r');
        const qsizetype open = i;
        i += triple ? 3 : 1;
        bool spaced = false;
        bool closed = false;
        int interpolation = 0;
        QChar opener;
        QChar closer;
        // The string's characters, marked Named for now.
        for (; i < size; ++i) {
            const QChar d = code.at(i);
            if (d == u'\n' && !multiLine) {
                break; // a plain string ends at the line's end
            }
            if (interpolation > 0) {
                if (d == opener) {
                    ++interpolation;
                } else if (d == closer) {
                    --interpolation;
                }
                continue;
            }
            if (d == u'$' && at(i + 1) == u'{') {
                interpolation = 1;
                opener = u'{';
                closer = u'}';
                ++i;
                continue;
            }
            if (fString && d == u'{' && at(i + 1) != u'{') {
                interpolation = 1;
                opener = u'{';
                closer = u'}';
                continue;
            }
            if (d == u'\\' && at(i + 1) == u'(' && language == u"swift"_s) {
                interpolation = 1;
                opener = u'(';
                closer = u')';
                ++i;
                continue;
            }
            if (d == u'\\') {
                out.marks[i] = Named;
                if (i + 1 < size) {
                    out.marks[++i] = Named;
                }
                continue;
            }
            if (triple ? (d == c && at(i + 1) == c && at(i + 2) == c) : d == c) {
                closed = true;
                break;
            }
            spaced = spaced || d.isSpace();
            out.marks[i] = Named;
        }
        if (multiLine && !closed) {
            // Never closed: a misreading. Read it as code after all.
            out.marks.fill(Code, size);
            for (qsizetype k = open; k < size; ++k) {
                out.marks[k] = Code;
            }
            i = open;
            continue;
        }
        if (spaced) {
            for (qsizetype k = open; k < i; ++k) {
                if (out.marks.at(k) == Named) {
                    out.marks[k] = Prose;
                }
            }
        }
        if (triple && closed) {
            i += 2;
        }
    }
    return out;
}

// The types a file's variables are declared with (see declaredTypes): in
// the whole file (a script's or a class's own), and inside each function,
// where its own declarations count first, so a parameter `people:
// List<…>` says nothing about another function's `val people = …`. An
// empty type is a name declared there with none written, or with two: a
// use of it then says nothing. Not in Kognit.
struct DeclaredTypes {
    struct In {
        // The function's lines.
        int first = 0;
        int last = 0;
        QString type;
    };
    QHash<QString, QString> file;
    QHash<QString, QList<In>> functions;

    bool isEmpty() const
    {
        return file.isEmpty() && functions.isEmpty();
    }
    // The type `name` was declared with where `line` is.
    QString of(const QString &name, int line) const
    {
        if (const auto found = functions.constFind(name); found != functions.cend()) {
            // The innermost function around the line, as a nested one
            // starts later.
            const In *best = nullptr;
            for (const In &in : *found) {
                if (in.first <= line && line <= in.last && (!best || in.first > best->first)) {
                    best = &in;
                }
            }
            if (best) {
                return best->type;
            }
        }
        return file.value(name);
    }
};

// Words before a name that make `name(` no declaration: `return load(x)`
// calls it, `void load(int x)` declares it.
bool callsAfter(QStringView word)
{
    static const QSet<QString> words{u"return"_s, u"else"_s, u"case"_s,  u"new"_s,     u"delete"_s,   u"throw"_s,  u"co_return"_s, u"co_await"_s,
                                     u"co_yield"_s, u"emit"_s, u"Q_EMIT"_s, u"sizeof"_s, u"decltype"_s, u"typeid"_s, u"not"_s,       u"and"_s,
                                     u"or"_s,     u"await"_s, u"yield"_s, u"do"_s,      u"goto"_s};
    return words.contains(word.toString());
}

// Whether the name starting at `at` on a C or C++ line, followed by `(`,
// declares (or defines) a function or a variable rather than calling one: a
// type is written before it, perhaps through `Owner::` (`void load(int x);`,
// `QString Tree::path() const`, `QFile file(path);`). Moved here from
// blast_radius, which reads it from CodeMap::Written::declares.
bool declaresAt(QStringView code, qsizetype at)
{
    // Back over `Owner::` and `ns::Owner::`.
    for (;;) {
        qsizetype i = at;
        while (i > 0 && code.at(i - 1).isSpace()) {
            --i;
        }
        if (i >= 2 && code.mid(i - 2, 2) == u"::") {
            qsizetype w = i - 2;
            while (w > 0 && (isWordChar(code.at(w - 1)) || code.at(w - 1) == u'~')) {
                --w;
            }
            if (w == i - 2) {
                break; // `::name`: from the top namespace, as a call writes it
            }
            at = w;
            continue;
        }
        break;
    }
    qsizetype i = at;
    while (i > 0 && code.at(i - 1).isSpace()) {
        --i;
    }
    if (i == 0) {
        return false; // the line starts with it: a call (a constructor's too)
    }
    const QChar before = code.at(i - 1);
    if (before == u'>' && i >= 2 && code.at(i - 2) == u'-') {
        return false; // `session->load(`: a call through a pointer
    }
    if (before == u'*' || before == u'&' || before == u'>') {
        // `Foo *make(`, `const Foo &get(`, `QList<int> all(`. But `a * f(x)`
        // and `x > f(y)` are expressions, so only before the line's first
        // `=` or `(`.
        const QStringView head = code.first(i);
        if (head.contains(u'=') || head.contains(u'(') || head.contains(u"return") || trimStart(head).startsWith(u'#')) {
            return false;
        }
        // And with a type before them: not a line going on from the one
        // above (`&& check(x)`, `* scale(x)`). A `>` closes a `<`, as
        // `stream >> read(x)` doesn't. Not in blast_radius before.
        qsizetype t = i;
        while (t > 0 && (code.at(t - 1) == u'*' || code.at(t - 1) == u'&' || code.at(t - 1) == u'>' || code.at(t - 1).isSpace())) {
            --t;
        }
        return t > 0 && (before != u'>' || head.contains(u'<'));
    }
    if (!isWordChar(before)) {
        return false;
    }
    qsizetype w = i;
    while (w > 0 && isWordChar(code.at(w - 1))) {
        --w;
    }
    const QStringView word = code.mid(w, i - w);
    const QStringView head = code.first(w);
    // `#define LOAD(x) load(x)` declares LOAD, and calls load.
    if (trimStart(head).startsWith(u'#')) {
        return word == u"define";
    }
    if (callsAfter(word)) {
        return false;
    }
    return !head.contains(u'=') && !head.contains(u'(');
}

// Go through the words of `text` (runs of letters, digits and `_`), outside
// comments and sentences in strings, calling `seen(word, line, dotted,
// follow, qualifier)` for each: whether it came straight after a `.`, what
// comes after it, and the name of a type written just before it (`Base64`
// in `Base64.decode`, `QFile` in `QFile::exists`), if any. `language` is the
// file's family (languageOf), `comment` its comment marker, and `types` the
// types its variables are declared with (`var start: StartScreen`): a word
// after `start.` is then written after StartScreen. `text` starts at the
// file's line `firstLine`.
template<typename Seen>
void eachWord(const QString &text, const QString &comment, const QString &language, const DeclaredTypes &types, Seen seen, int firstLine = 1)
{
    const bool lexed = comment == u"//"_s || language == u"py"_s || language == u"gd"_s;
    const bool cFamily = language == u"c"_s;
    const Lexed read = lexed ? lex(text, language) : Lexed{text, QByteArray()};
    const QString &code = read.text;
    const QList<QStringView> lines = linesOf(code);
    const auto isWord = [](QChar c) {
        return c.unicode() >= 0x80 || (c.unicode() < 0x80 && (c.isLetterOrNumber() || c == u'_'));
    };
    for (qsizetype index = 0; index < lines.size(); ++index) {
        const QStringView line = lexed ? lines.at(index) : withoutComment(lines.at(index), comment);
        // `import androidx.activity.compose.setContent`, `package com.x`:
        // the parts before a `.` name packages, not anything defined here.
        // Not in Kognit.
        const QStringView opening = trimStart(line);
        const bool importLine = opening.startsWith(u"import ") || opening.startsWith(u"package ") || opening.startsWith(u"using ");
        qsizetype i = 0;
        while (i < line.size()) {
            if (!isWord(line.at(i))) {
                ++i;
                continue;
            }
            const qsizetype start = i;
            while (i < line.size() && isWord(line.at(i))) {
                ++i;
            }
            // After a `.`, but not after JavaScript's spread `...`:
            // `...lines(x)` is a call of `lines`, not a method.
            const bool spread = start >= 3 && line.mid(start - 3, 3) == u"...";
            const bool dotted = start > 0 && line.at(start - 1) == u'.' && !spread;
            // What follows the word, spaces skipped.
            const QStringView rest = trimStart(line.mid(i));
            Follow follow = Follow::Other;
            if (rest.startsWith(u'(') || rest.startsWith(u"::<")) {
                follow = cFamily && !dotted && rest.startsWith(u'(') && declaresAt(line, start) ? Follow::Declared : Follow::Call;
            } else if (rest.startsWith(u"::")) {
                follow = Follow::Path;
            } else if (rest.startsWith(u'!') && !rest.startsWith(u"!=")) {
                follow = Follow::Macro;
            } else if (start >= 2 && line.mid(start - 2, 2) == u"::") {
                // A function handed on by name, as good as a call:
                // Kotlin's `let(::shortFolder)` and `AgentService::wanted`,
                // C++'s `connect(x, &Foo::changed, …)`. Not in Kognit.
                follow = Follow::Call;
            }
            if (importLine && rest.startsWith(u'.')) {
                continue;
            }
            // Inside a string: a sentence's words are no uses, and a name
            // written there is named, not called.
            if (!read.marks.isEmpty()) {
                const qsizetype at = (line.data() - code.data()) + start;
                const char mark = at >= 0 && at < read.marks.size() ? read.marks.at(at) : char(Code);
                if (mark == Prose) {
                    continue;
                }
                if (mark == Named) {
                    follow = Follow::Named;
                }
            }
            // The type's name in front: a word before the `.` or `::` that
            // starts with a capital and has small letters too (`Base64`, not
            // an enum's `CLAUDE` or `JSON`, whose members are the values').
            const auto typeBefore = [&](qsizetype mark) -> QStringView {
                qsizetype from = mark;
                while (from > 0 && isWord(line.at(from - 1))) {
                    --from;
                }
                const QStringView before = line.mid(from, mark - from);
                const bool typeLike = !before.isEmpty() && before.at(0).isUpper() && std::any_of(before.cbegin() + 1, before.cend(), [](QChar c) {
                    return c.isLower();
                });
                return typeLike ? before : QStringView();
            };
            QString qualifier;
            const qsizetype mark = dotted ? start - 1 : (start >= 2 && line.mid(start - 2, 2) == u"::") ? start - 2 : -1;
            if (mark > 0 && line.at(mark - 1) == u')') {
                // On what a type's own call gave back, `Toast.makeText(…)
                // .show()`: that type's (marked with a `)`). Not in Kognit.
                qsizetype open = mark - 1;
                for (int depth = 0; open >= 0; --open) {
                    depth += line.at(open) == u')' ? 1 : line.at(open) == u'(' ? -1 : 0;
                    if (depth == 0) {
                        break;
                    }
                }
                qsizetype callee = open;
                while (callee > 0 && isWord(line.at(callee - 1))) {
                    --callee;
                }
                if (open > 0 && callee < open && callee >= 2 && line.at(callee - 1) == u'.') {
                    const QStringView root = typeBefore(callee - 1);
                    if (!root.isEmpty()) {
                        qualifier = root.toString() + u')';
                    }
                }
            } else if (mark > 0) {
                qualifier = typeBefore(mark).toString();
                if (qualifier.isEmpty() && dotted && !types.isEmpty()) {
                    // A variable of a declared type: `start.open()`,
                    // `controller?.stop()`, `panel!!.show()`.
                    qsizetype end = mark;
                    while (end > 0 && (line.at(end - 1) == u'?' || line.at(end - 1) == u'!')) {
                        --end;
                    }
                    qsizetype from = end;
                    while (from > 0 && isWord(line.at(from - 1))) {
                        --from;
                    }
                    if (from < end) {
                        qualifier = types.of(line.mid(from, end - from).toString(), int(index) + firstLine);
                    }
                }
            }
            seen(line.mid(start, i - start), int(index) + firstLine, dotted, follow, QStringView(qualifier));
        }
    }
}

// ---- Definitions and files ---------------------------------------------

// One definition: a function, a type, a class.
struct Def {
    // Index into the map's files.
    int file = 0;
    // 1-based line.
    int line = 0;
    // How far in it is nested (the outline's depth), which says where its
    // body ends: at the next definition no deeper than it.
    int depth = 0;
    // "fn", "struct", "class", "func"… as written.
    QString keyword;
    QString name;
    // Why it is left out of the "possibly unused" list, when it is:
    // something other than a mention of its name reaches it. Empty if not.
    QString reachedBy;
    // The names of the type or class a method belongs to: `Tree` for a
    // function inside `impl Tree`; for a GDScript function, its script's
    // `class_name` and file name (`Ledger`, `ledger`), since a script is a
    // class. Its uses are only looked for in files that say one of them:
    // `.size()` in a file that never mentions the ledger is some other
    // thing's. Empty for what stands alone.
    QStringList owners;
    // How a use of it is written: see Form.
    Form form = Form::Mention;
    // A top-level function, class or variable of a JavaScript module:
    // another JavaScript file reaches it only by importing it.
    bool inModule = false;
    // Seen only in its own file: a QML id, or a function inside a function.
    bool fileLocal = false;
    // For a function inside a function, that function's name.
    QString inside;
    // A Python method's class's bases: it may override one of theirs.
    QStringList bases;
    // Other words that are uses of it, whichever way they are written: a
    // QML signal's handler (`onReported` for `reported`), a property's
    // change handler (`onTextChanged`).
    QStringList aliases;

    // A function (its uses are calls) rather than a type, a module or a
    // signal.
    bool isFunction() const
    {
        return form == Form::PlainCall || form == Form::AnyCall;
    }
};

// What a JavaScript file can use from the project's modules, from its own
// `import` statements.
struct Sight {
    // By name. For each file it takes names from: the name there, and the
    // name here (`import { load as fetchAll }` is `load`, `fetchAll`). A
    // name handed on by a file in between (`export … from`) is listed under
    // the file that really defines it.
    QHash<int, QHash<QString, QString>> named;
    // The files it has whole, behind one name: `import * as store`,
    // `import('./store.js')`.
    QSet<int> whole;
    // Names imported from somewhere that is not a file that was read (a
    // package, a path the bundler rewrites): the name there, and here. Such
    // an import may still be of one of the project's own things.
    QHash<QString, QString> loose;
};

// The imports of the file at `rel`, read from `text`, for the languages
// whose imports are read: JavaScript and TypeScript, the `<script>` of a Vue
// or Svelte component, and Python.
std::optional<Imports::Module> importsOf(const QString &rel, const QString &text)
{
    if (isScript(rel)) {
        return Imports::scan(text);
    }
    if (rel.endsWith(u".vue"_s) || rel.endsWith(u".svelte"_s)) {
        Imports::Module module = Imports::scan(Imports::scriptPart(text));
        // What a component exports is the component itself; the import rule
        // is not applied to what it uses either (see importsRule).
        module.isModule = false;
        return module;
    }
    if (rel.endsWith(u".py"_s)) {
        return Imports::scanPython(text);
    }
    return std::nullopt;
}

// The files a C, C++ or QML file names (`#include "x.h"`, `import
// "components"`), or a Godot script, scene or project.godot loads
// (`preload("res://enemy.gd")`), or a CMakeLists.txt lists, for blast_radius
// only: the map's counting doesn't use them. Not in Kognit.
QList<Imports::Import> namedFilesOf(const QString &rel, const QString &text)
{
    static const QSet<QString> cFamily{u"c"_s, u"h"_s, u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s, u"hxx"_s};
    static const QSet<QString> godotData{u"tscn"_s, u"tres"_s, u"godot"_s};
    const QString ext = extensionOf(rel);
    if (cFamily.contains(ext)) {
        return Imports::scanIncludes(text).imports;
    }
    if (ext == u"qml"_s) {
        return Imports::scanQmlImports(text).imports;
    }
    if (ext == u"gd"_s || godotData.contains(ext)) {
        return Imports::scanGodotPaths(text, ext == u"gd"_s).imports;
    }
    if (isBuildList(rel)) {
        return Imports::scanBuildSources(text).imports;
    }
    return {};
}

// One file that was read.
struct FileEntry {
    // Its path inside the project, with '/' between the parts.
    QString rel;
    QString text;
    // The marker that starts a comment in it, if it is code; else empty.
    QString comment;
    // Appearances of each *defined* name in this file (comments left out,
    // and the lists of names in `import` and `export` statements).
    QHash<QString, Count> words;
    // Those of them written after a type's name (`Base64.decode`), by that
    // name: some are another type's (see Data::foreign).
    QHash<QString, QHash<QString, Count>> qualified;
    // The types its variables and parameters are declared with: `start`
    // for `var start: StartScreen` (see declaredTypes).
    DeclaredTypes types;
    // Its `import` and `export` statements, for JavaScript, TypeScript,
    // components and Python.
    std::optional<Imports::Module> module;
    // The files it names, if it's C, C++, QML or Godot's (namedFilesOf).
    QList<Imports::Import> named;
    // What its imports let it use from the project's other modules.
    Sight sight;
    // Someone else's code kept inside the project (`vendor/`): mapped, so
    // that calls into it can be answered, but not ranked or suspected.
    bool thirdParty = false;
    // Its family of languages (languageOf).
    QString language;
    // A file of tests (isTestFile) whose strings are its data (code for a
    // code reader, a message's keys), no uses. Not GDScript's, JavaScript's
    // or QML's, whose tests call and connect by name (`call("_test_x")`,
    // `connect("hit", …)`, `signalName: "clicked"`).
    bool testData = false;
    // Its definitions: this part of the map's defs.
    int defsBegin = 0;
    int defsEnd = 0;

    FileEntry() = default;
    FileEntry(const QString &rel_, const QString &text_)
        : rel(rel_)
        , text(text_)
        , comment(Outline::codeComment(rel_))
        , module(importsOf(rel_, text_))
        , named(namedFilesOf(rel_, text_))
        , thirdParty(isThirdParty(rel_))
        , language(languageOf(rel_, comment))
        , testData(isTestFile(rel_) && language != u"gd"_s && language != u"js"_s && language != u"qml"_s)
    {
    }

    // Its `import` and `export` statements, if it has any: a JavaScript file
    // without them is an old-style script whose functions are global.
    const Imports::Module *asModule() const
    {
        return module && module->isModule ? &*module : nullptr;
    }

    // Whether the import rule applies to the names this file uses: a
    // JavaScript or TypeScript file, which brings in another module's things
    // only by importing them. A component (`.vue`, `.svelte`) or a Python
    // file has its imports read, but they only tie files: Nuxt hands
    // components things unasked, and Python reaches code in ways the text
    // does not show.
    bool importsRule() const
    {
        return module.has_value() && isScript(rel);
    }

    // Whether `line` is inside an import or export statement's list.
    bool listsNamesAt(int line) const
    {
        return module && module->listsNamesAt(line);
    }
};

// How one JavaScript file can reach a top-level thing of a module.
struct Reach {
    enum Kind {
        // The import rule does not apply (another language, an old-style
        // script, the thing's own file): the name is looked for as it is.
        Unruled,
        // Not at all: the file imports nothing that gives it.
        No,
        // Under this name: `import { load }`, `import { load as fetchAll }`.
        Named,
        // Through a name for the whole module: `store.load(…)`.
        Whole,
    } kind = Unruled;
    QString local;
};

// Where the name `asked`, as file `file` exports it, is really defined: the
// file and the name it has there. A file may only hand on what another
// defines (`export { load } from './store.js'`), so this follows the name to
// its home. The name comes back empty for a default export that has none
// (`export default { … }`).
std::optional<std::pair<int, QString>> origin(const QList<FileEntry> &files, int file, const QString &asked, int hops)
{
    const std::optional<Imports::Module> &module = files.at(file).module;
    if (!module || hops > MaxHops) {
        return std::nullopt; // no module, or files that hand a name round in a circle
    }
    for (const auto &[exported, local] : module->exports) {
        if (exported != asked) {
            continue;
        }
        // Exported from here; but it may have been imported first:
        // `import { load } from './store.js'; export { load };`.
        if (!local.isEmpty()) {
            for (const Imports::Import &import : module->imports) {
                if (import.reexport || !import.target) {
                    continue;
                }
                for (const auto &[theirs, ours] : import.names) {
                    if (ours == local) {
                        return origin(files, *import.target, theirs, hops + 1);
                    }
                }
            }
        }
        return std::make_pair(file, local);
    }
    for (const Imports::Import &import : module->imports) {
        if (!import.reexport || !import.target) {
            continue;
        }
        std::optional<std::pair<int, QString>> found;
        if (import.whole) {
            // `export * from` hands on everything but the default.
            if (asked != u"default"_s) {
                found = origin(files, *import.target, asked, hops + 1);
            }
        } else {
            for (const auto &[theirs, ours] : import.names) {
                if (ours == asked) {
                    found = origin(files, *import.target, theirs, hops + 1);
                    break;
                }
            }
        }
        if (found) {
            return found;
        }
    }
    return std::nullopt;
}

// What file `user` can use from the project's modules: see Sight.
Sight sightOf(const QList<FileEntry> &files, int user)
{
    Sight sight;
    const std::optional<Imports::Module> &module = files.at(user).module;
    if (!module) {
        return sight;
    }
    for (const Imports::Import &import : module->imports) {
        if (import.reexport) {
            continue;
        }
        if (!import.target) {
            for (const auto &[theirs, ours] : import.names) {
                sight.loose.insert(theirs, ours);
            }
            continue;
        }
        for (const auto &[theirs, ours] : import.names) {
            const std::optional<std::pair<int, QString>> home = origin(files, *import.target, theirs, 0);
            if (!home) {
                continue;
            }
            if (home->second.isEmpty()) {
                // A default export with no name: the file's functions are
                // reached through the name the import gave it.
                sight.whole.insert(home->first);
            } else {
                sight.named[home->first].insert(home->second, ours);
            }
        }
        if (import.whole) {
            // The file itself, and every file it hands names on from.
            QList<int> todo = {*import.target};
            while (!todo.isEmpty()) {
                const int file = todo.takeLast();
                if (sight.whole.contains(file)) {
                    continue; // seen already
                }
                sight.whole.insert(file);
                if (const std::optional<Imports::Module> &handing = files.at(file).module) {
                    for (const Imports::Import &handedOn : handing->imports) {
                        if (handedOn.reexport && handedOn.target) {
                            todo.append(*handedOn.target);
                        }
                    }
                }
            }
        }
    }
    return sight;
}

} // namespace

// ---- The map -----------------------------------------------------------

namespace
{

// Lines of one file that are in one function.
struct Place {
    // The function (its place in the defs); -1 for code at the top of the
    // file.
    int inside = -1;
    QList<int> lines;
};

// One file's uses of a name.
struct FileUses {
    int file = 0;
    quint32 uses = 0;
    // Where: the lines, grouped by the function they are in (the first few
    // hundred).
    QList<Place> places;
};

// A function of the project that another one calls.
struct Callee {
    QString name;
    // Its definitions: several when the name is shared and the call may be
    // of any of them.
    QList<int> defs;
    // How many times it is called.
    quint32 count = 0;
};

// Everything about one name: see Data::reportOf.
struct NameReport {
    // The definitions asked about. Several when they share the name: the
    // uses are then of any of them.
    QList<int> defs;
    // How many more definitions have the same name and were not asked
    // about.
    int sharing = 0;
    // The files that use it, the one with the most uses first.
    QList<FileUses> users;
    // For a function nothing calls: the files that write its name with no
    // call (handed over by name, or named in text), and the lines.
    QList<std::pair<int, QList<int>>> named;
    // For a method: calls written its way in files that never name its type,
    // left out of `users`. Kotlin infers types (`controller.sendPrompt(…)`
    // with no AgentController in sight), so some are surely its; others are
    // another type's method of the same name. Not in Kognit.
    QList<FileUses> maybe;
    // For one function: the project's functions it calls, the most called
    // first.
    std::optional<QList<Callee>> calls;

    quint32 totalUses() const
    {
        quint32 total = 0;
        for (const FileUses &user : users) {
            total += user.uses;
        }
        return total;
    }
};

// One definition in a file's report.
struct Defined {
    int def = 0;
    quint32 uses = 0;
    // For a function: how often its name is written with no call.
    quint32 passed = 0;
    // How many other definitions have the same name (the uses may be
    // theirs).
    int sharing = 0;
    // A method's uses in files that never name its type: maybe its.
    quint32 maybe = 0;

    // "3 uses", "0 uses, 2 maybe", or for a function that is only handed
    // over by name, "0 calls, but named 1 time".
    QString usesText() const
    {
        const QString maybes = maybe > 0 ? u", "_s + QString::number(maybe) + u" maybe"_s : QString();
        if (uses == 0 && passed > 0) {
            return u"0 calls, but named "_s + plural(passed, u"time"_s) + maybes;
        }
        return plural(uses, u"use"_s) + maybes;
    }
};

// A tie between two files.
struct Tie {
    int file = 0;
    quint32 uses = 0;
    // The names a JavaScript `import` takes ("everything" for the whole
    // file). Empty for a tie found by name alone.
    QStringList names;

    // "5 uses (imports load, save)".
    QString text() const
    {
        QString imports;
        if (names.size() > MaxNamesShown) {
            imports = u"imports "_s + names.mid(0, MaxNamesShown).join(u", "_s) + u" and "_s + QString::number(names.size() - MaxNamesShown) + u" more"_s;
        } else if (!names.isEmpty()) {
            imports = u"imports "_s + names.join(u", "_s);
        }
        if (uses == 0 && imports.isEmpty()) {
            // `import './setup.js'`: loaded, and nothing taken.
            return u"imported for what it does when loaded"_s;
        }
        if (imports.isEmpty()) {
            return plural(uses, u"use"_s);
        }
        if (uses == 0) {
            // Imported, and nothing of it seen in use: a variable the map
            // does not follow, or an import left behind.
            return imports;
        }
        return plural(uses, u"use"_s) + u" ("_s + imports + u')';
    }
};

// Everything about one file: see Data::fileReport.
struct FileReport {
    int file = 0;
    QList<Defined> defines;
    // The files it uses code from, and the files that use its code.
    QList<Tie> leansOn;
    QList<Tie> usedBy;
    // The files whose uses of its methods are maybes (they never name the
    // type): Kotlin's `controller.stop()` with the type inferred.
    QList<Tie> maybeBy;
    // What it imports that is not a file that was read: packages.
    QStringList outside;
};

// An entry of the nest of types a row is inside of: see definitions().
struct Nest {
    int depth = 0;
    QString name;
    // Why its methods are reached without being named, if they are:
    // `impl Trait for Type`, a TypeScript interface.
    QString why;
    // A Python class's bases, by their last names (`SimpleHTTPRequestHandler`
    // for `http.server.SimpleHTTPRequestHandler`).
    QStringList bases;
};

// The bases of a Python class, from its line: `class Handler(http.server.
// SimpleHTTPRequestHandler, metaclass=M):` gives SimpleHTTPRequestHandler.
QStringList pythonBases(QStringView line)
{
    const qsizetype open = line.indexOf(u'(');
    const qsizetype close = line.lastIndexOf(u')');
    QStringList bases;
    if (open < 0 || close < open) {
        return bases;
    }
    for (QStringView part : line.sliced(open + 1, close - open - 1).split(u',')) {
        part = part.trimmed();
        if (part.isEmpty() || part.contains(u'=') || part == u"object") {
            continue;
        }
        bases.append(part.sliced(part.lastIndexOf(u'.') + 1).toString());
    }
    return bases;
}

// The keywords of what opens a body of its own methods: a type or class.
const QStringList TypeWords = {u"class"_s,  u"struct"_s, u"trait"_s, u"interface"_s, u"record"_s,    u"object"_s,   u"protocol"_s,
                               u"extension"_s, u"module"_s, u"Class"_s, u"Module"_s,    u"Structure"_s, u"Interface"_s};

// What a C++ class's body defines that the outline doesn't list (it lists
// what has a body, and types): a Q_PROPERTY, read from QML as
// `session.replaying`; a signal, only declared (moc writes it), emitted as
// `Q_EMIT replayingChanged()` and handled in QML as `onReplayingChanged`;
// and an enum's values (`ChatModel::OutcomeRole`, QML's
// `AgentSession.AuthRequired`). Appended to `defs` for the file `index`,
// whose outline is `items`. Not in Kognit.
void cppMembers(int index, const FileEntry &file, const QList<Outline::Item> &items, const QString &reachedBy, QList<Def> &defs)
{
    if (!file.text.contains(u'{')) {
        return;
    }
    // This file's definitions so far, from the outline.
    qsizetype firstHere = defs.size();
    while (firstHere > 0 && defs.at(firstHere - 1).file == index) {
        --firstHere;
    }
    // Comments blanked; strings and characters are stepped over below.
    const Lexed read = lex(file.text, file.language);
    const QString &code = read.text;
    const auto inString = [&](qsizetype at) {
        return !read.marks.isEmpty() && at < read.marks.size() && read.marks.at(at) != Code;
    };
    // Where each line starts in `code`.
    QList<qsizetype> starts{0};
    for (qsizetype at = 0; at < code.size(); ++at) {
        if (code.at(at) == u'\n') {
            starts.append(at + 1);
        }
    }
    const auto lineOf = [&](qsizetype at) {
        return int(std::upper_bound(starts.cbegin(), starts.cend(), at) - starts.cbegin());
    };
    const auto lineText = [&](int line) {
        const qsizetype from = starts.at(line - 1);
        const qsizetype to = line < starts.size() ? starts.at(line) - 1 : code.size();
        return QStringView(code).mid(from, to - from);
    };
    // The body of the type on `line`: from its `{` to the `}` that closes
    // it, as places in `code`. None for `class X;`.
    const auto bodyOf = [&](int line) -> std::optional<std::pair<qsizetype, qsizetype>> {
        if (line < 1 || line > starts.size()) {
            return std::nullopt;
        }
        qsizetype at = starts.at(line - 1);
        for (; at < code.size(); ++at) {
            const QChar c = code.at(at);
            if (inString(at)) {
                continue;
            }
            if (c == u'{') {
                break;
            }
            if (c == u';') {
                return std::nullopt;
            }
        }
        const qsizetype open = at;
        int depth = 0;
        for (; at < code.size(); ++at) {
            const QChar c = code.at(at);
            if (inString(at)) {
                continue;
            }
            if (c == u'\'' && at + 2 < code.size() && code.at(at + 2) == u'\'') {
                at += 2; // '{'
            } else if (c == u'{') {
                ++depth;
            } else if (c == u'}' && --depth == 0) {
                return std::make_pair(open, at);
            }
        }
        return std::nullopt;
    };
    struct Body {
        QString name;
        int depth = 0;
        qsizetype open = 0;
        qsizetype close = 0;
    };
    QList<Body> classes;
    QList<std::pair<Outline::Item, Body>> enums;
    for (const Outline::Item &item : items) {
        const bool type = item.label.startsWith(u"class "_s) || item.label.startsWith(u"struct "_s);
        const bool isEnum = item.label.startsWith(u"enum "_s);
        if (!type && !isEnum) {
            continue;
        }
        if (const auto body = bodyOf(item.line)) {
            const Body found{item.label.mid(item.label.indexOf(u' ') + 1), item.depth, body->first, body->second};
            if (type) {
                classes.append(found);
            } else {
                enums.append({item, found});
            }
        }
    }
    // The innermost class a place in `code` is in.
    const auto classAt = [&](qsizetype at) -> const Body * {
        const Body *in = nullptr;
        for (const Body &body : classes) {
            if (body.open < at && at < body.close && (!in || body.open > in->open)) {
                in = &body;
            }
        }
        return in;
    };
    const auto add = [&](int line, int depth, const QString &keyword, const QString &name, const QStringList &owners, Form form) {
        // (What the outline listed already is its.)
        for (qsizetype d = firstHere; d < defs.size(); ++d) {
            if (defs.at(d).line == line && defs.at(d).name == name) {
                return;
            }
        }
        Def def;
        def.file = index;
        def.line = line;
        def.depth = depth;
        def.keyword = keyword;
        def.name = name;
        def.reachedBy = reachedBy;
        def.owners = owners;
        def.form = form;
        defs.append(def);
    };
    const auto ownersOf = [](const QString &type) {
        return QStringList{type, type.left(1).toLower() + type.mid(1)};
    };
    static const QRegularExpression property(uR"re(\bQ_PROPERTY\s*\()re"_s);
    static const QRegularExpression signalsLine(uR"re(^\s*(?:signals|Q_SIGNALS)\s*:)re"_s);
    static const QRegularExpression sectionLine(uR"re(^\s*(?:(?:public|private|protected)\b[^:;(]*|slots|Q_SLOTS)\s*:(?!:))re"_s);
    static const QRegularExpression voidLine(uR"re(^\s*(?:Q_SIGNAL\s+)?void\s+([A-Za-z_]\w*)\s*\()re"_s);
    static const QRegularExpression oneSignal(uR"re(\bQ_SIGNAL\s+void\s+([A-Za-z_]\w*)\s*\()re"_s);
    static const QStringList propertyWords = {u"READ"_s, u"WRITE"_s, u"MEMBER"_s, u"RESET"_s, u"NOTIFY"_s, u"BINDABLE"_s};
    for (const Body &body : std::as_const(classes)) {
        bool inSignals = false;
        for (int line = lineOf(body.open) + 1; line < lineOf(body.close); ++line) {
            const QStringView text = lineText(line);
            const qsizetype lineStart = starts.at(line - 1);
            // Only what is this class's own, not a nested class's.
            if (classAt(lineStart + (text.size() - trimStart(text).size())) != &body) {
                continue;
            }
            if (signalsLine.matchView(text).hasMatch()) {
                inSignals = true;
                continue;
            }
            if (sectionLine.matchView(text).hasMatch()) {
                inSignals = false;
                continue;
            }
            if (const QRegularExpressionMatch m = property.matchView(text); m.hasMatch() && !inString(lineStart + m.capturedStart())) {
                // `Q_PROPERTY(QString command READ command NOTIFY changed)`:
                // the word before the first of its words, over a line or
                // two.
                QString inside = text.mid(m.capturedEnd()).toString();
                for (int next = line + 1; !inside.contains(u')') && next < lineOf(body.close) && next <= line + 3; ++next) {
                    inside += u' ' + lineText(next).toString();
                }
                const QStringList words = inside.left(inside.indexOf(u')')).split(QRegularExpression(u"\\s+"_s), Qt::SkipEmptyParts);
                for (qsizetype w = 1; w < words.size(); ++w) {
                    if (propertyWords.contains(words.at(w))) {
                        QString name = words.at(w - 1);
                        while (name.startsWith(u'*') || name.startsWith(u'&')) {
                            name.remove(0, 1);
                        }
                        if (!name.isEmpty() && (name.at(0).isLetter() || name.at(0) == u'_')) {
                            add(line, body.depth + 1, u"Q_PROPERTY"_s, name, ownersOf(body.name), Form::Mention);
                        }
                        break;
                    }
                }
                continue;
            }
            const QRegularExpressionMatch m = inSignals ? voidLine.matchView(text) : oneSignal.matchView(text);
            if (m.hasMatch()) {
                const QString name = m.captured(1);
                add(line, body.depth + 1, u"signal"_s, name, ownersOf(body.name), Form::AnyCall);
                Def &def = defs.last();
                if (def.name == name && def.line == line) {
                    def.aliases = {u"on"_s + name.left(1).toUpper() + name.mid(1)};
                }
            }
        }
    }
    // An enum's values, from its `{` to its `}`: `A = 1 << 2, B, C`.
    for (const auto &[item, body] : std::as_const(enums)) {
        const Body *in = classAt(body.open);
        const bool scoped = lineText(item.line).contains(u"enum class"_s) || lineText(item.line).contains(u"enum struct"_s);
        QStringList owners;
        if (scoped || in) {
            owners.append(body.name);
        }
        if (in) {
            owners.append(in->name);
        }
        int depth = 0;
        bool wanted = true; // at the start of a value
        for (qsizetype at = body.open + 1; at < body.close; ++at) {
            const QChar c = code.at(at);
            if (inString(at)) {
                continue;
            }
            if (c == u'#' && (at == 0 || trimStart(lineText(lineOf(at)).left(at - starts.at(lineOf(at) - 1))).isEmpty())) {
                at = starts.value(lineOf(at), code.size()) - 1; // `#ifdef`, to the line's end
                continue;
            }
            // (Not `<`, which `1 << 2` writes.)
            if (c == u'(' || c == u'{' || c == u'[') {
                ++depth;
            } else if (c == u')' || c == u'}' || c == u']') {
                --depth;
            } else if (c == u',' && depth == 0) {
                wanted = true;
            } else if (wanted && (c.isLetter() || c == u'_')) {
                qsizetype end = at;
                while (end < body.close && isWordChar(code.at(end))) {
                    ++end;
                }
                add(lineOf(at), item.depth + 1, u"enumerator"_s, code.mid(at, end - at), owners, Form::Mention);
                at = end - 1;
                wanted = false;
            } else if (!c.isSpace()) {
                wanted = false;
            }
        }
    }
}

// The definitions in one file, from the outline's rows, appended to `defs`.
void findDefinitions(int index, const FileEntry &file, QList<Def> &defs)
{
    const QList<QStringView> lines = linesOf(file.text);
    // Where this file's definitions start in the list.
    const qsizetype first = defs.size();
    const bool isGdscript = file.rel.endsWith(u".gd"_s);
    const bool isGo = file.rel.endsWith(u".go"_s);
    // A QML file is a type named after the file (TodoRow.qml is `TodoRow`),
    // and what it defines belongs to that type. Not in Kognit.
    const bool isQml = file.rel.endsWith(u".qml"_s);
    const QString qmlType = isQml ? QFileInfo(file.rel).completeBaseName() : QString();
    const bool generated = isGenerated(file.rel) || saysGenerated(file.text);
    // JavaScript and TypeScript, and whether this file is a module: one with
    // `import` or `export` statements.
    const bool script = isScript(file.rel);
    const Imports::Module *module = file.asModule();
    // The types and classes the row being read is nested in, outermost
    // first. A row belongs to the last one that is shallower than it.
    QList<Nest> nest;
    // Every row the row being read is nested in, by depth, whether it is a
    // function (a function inside one is that function's own) and its name.
    struct Row {
        int depth = 0;
        bool isFunction = false;
        QString name;
    };
    QList<Row> rows;
    static const QStringList localFunctions = {u"py"_s, u"rs"_s, u"java"_s, u"swift"_s, u"cs"_s, u"go"_s};
    const QList<Outline::Item> items = Outline::outline(file.rel, file.text);
    // A GDScript file is a class: its functions are that class's methods.
    // Other files know it by its `class_name`, or by its file name (in a
    // `preload` path, or as the variable holding one: `ledger.size()`).
    QStringList scriptNames;
    if (isGdscript) {
        const QString stem = QFileInfo(file.rel).completeBaseName();
        QStringList names = {pascalCase(stem), stem};
        for (const Outline::Item &item : items) {
            if (item.label.startsWith(u"class_name "_s)) {
                names.append(item.label.mid(11));
                break;
            }
        }
        names.removeAll(QString());
        // Only repeats next to each other go, as Rust's dedup does.
        for (qsizetype i = names.size() - 1; i > 0; --i) {
            if (names.at(i) == names.at(i - 1)) {
                names.removeAt(i);
            }
        }
        scriptNames = names;
    }
    for (const Outline::Item &item : items) {
        // "fn load", "struct Tree", "func (t *T) Walk", and "stop()" or
        // "Total()": a function listed by its shape, with no keyword.
        const qsizetype space = item.label.indexOf(u' ');
        const QString keyword = space >= 0 ? item.label.left(space) : u"function"_s;
        const QString rest = space >= 0 ? item.label.mid(space + 1) : item.label;
        // Leave the types this row is not inside of.
        nest.removeIf([&](const Nest &n) {
            return n.depth >= item.depth;
        });
        rows.removeIf([&](const Row &row) {
            return row.depth >= item.depth;
        });
        const bool inFunction = !rows.isEmpty() && rows.last().isFunction;
        if (keyword == u"impl"_s) {
            const QString name = implType(rest);
            if (!name.isEmpty()) {
                nest.append({item.depth, name, rest.contains(u" for "_s) ? u"a trait method, called through the trait"_s : QString(), {}});
            }
            continue;
        }
        // The name is the last word, without the `()` a function listed by
        // shape carries. `Type.name`, `module::name` and Go's receiver
        // `(t *Tree) Walk` say whose it is.
        QString last = rest.mid(rest.lastIndexOf(u' ') + 1);
        while (last.endsWith(u"()"_s)) {
            last.chop(2);
        }
        std::optional<QString> qualifier;
        QString name = last;
        const qsizetype cut = std::max(last.lastIndexOf(u'.'), last.lastIndexOf(u':'));
        if (cut >= 0) {
            const QString q = last.left(cut);
            const QString n = last.mid(cut + 1);
            if (q == u"module"_s && n == u"exports"_s && script) {
                // `module.exports = (…) => {`: the file's own function, which
                // a file that `require`s it calls by the name it gives it.
                name = u"exports"_s;
            } else {
                QString trimmed = q;
                while (trimmed.endsWith(u':')) {
                    trimmed.chop(1);
                }
                qualifier = trimmed;
                name = n;
            }
        }
        if (name.isEmpty()) {
            continue;
        }
        std::optional<QString> receiver;
        if (rest.startsWith(u'(') && rest.indexOf(u')') > 0) {
            const QStringList words = rest.mid(1, rest.indexOf(u')') - 1).split(u' ', Qt::SkipEmptyParts);
            if (!words.isEmpty()) {
                QString r = words.last();
                while (r.startsWith(u'*')) {
                    r.remove(0, 1);
                }
                receiver = r;
            }
        }
        std::optional<QString> writtenOwner;
        if (const std::optional<QString> q = qualifier ? qualifier : receiver) {
            const qsizetype at = std::max(q->lastIndexOf(u'.'), q->lastIndexOf(u':'));
            const QString part = q->mid(at + 1);
            if (!part.isEmpty()) {
                writtenOwner = part;
            }
        }
        // `window.load = …` and `exports.load = …` make a function every file
        // can reach, as `load(…)` or `window.load(…)`: it belongs to no
        // type, but is called both ways.
        const bool onGlobal = writtenOwner && GlobalObjects.contains(*writtenOwner);
        if (onGlobal) {
            writtenOwner.reset();
        }
        const QStringView source = item.line >= 1 && item.line <= lines.size() ? lines.at(item.line - 1) : QStringView();
        // What stands on the lines just above: attributes (`#[test]`,
        // `[Fact]`), annotations (`@Override`), decorators (`@app.route`).
        QList<QStringView> above;
        for (int back = 1; back <= 3; ++back) {
            const int l = item.line - 1 - back;
            if (l < 0) {
                continue;
            }
            if (l >= lines.size()) {
                continue;
            }
            const QStringView text = trimStart(lines.at(l));
            if (!(text.startsWith(u'#') || text.startsWith(u'@') || text.startsWith(u'[') || text.startsWith(u"///"))) {
                break;
            }
            // `@export var font` above `@onready var label` is a line of
            // its own, not label's annotation. Not in Kognit.
            if (text.startsWith(u'@') && !annotationsOnly(text)) {
                break;
            }
            above.append(text);
        }
        // `#[cfg(test)]` is not a test itself: it is code only tests use.
        bool forTestsOnly = false;
        bool isTest = name.startsWith(u"test_"_s) || (isGo && name.startsWith(u"Test"_s));
        // A test class (JUnit's, in Gradle's `src/test/`), which only the
        // test runner names. Not in Kognit.
        isTest = isTest
            || (TypeWords.contains(keyword) && (inTestFolder(file.rel) || name.endsWith(u"Test"_s) || name.endsWith(u"Tests"_s))
                && !file.rel.endsWith(u".qml"_s));
        bool annotated = callsByAnnotation(source);
        for (const QStringView line : above) {
            forTestsOnly = forTestsOnly || line.startsWith(u"#[cfg(test");
            // The attribute itself, up to its `]`: not a comment after it.
            const QStringView attribute = line.left(line.indexOf(u']') >= 0 ? line.indexOf(u']') : line.size());
            isTest = isTest || (attribute.startsWith(u"#[") && attribute.contains(u"test") && !attribute.startsWith(u"#[cfg("));
            // An annotation above, or in front on the same line: a framework
            // or a base class finds this by it. (Rust's `#[…]` attributes are
            // not that, tests aside.)
            annotated = annotated || callsByAnnotation(line);
        }
        const QString throughOwner = nest.isEmpty() ? QString() : nest.last().why;
        const std::optional<QString> owner = nest.isEmpty() ? std::nullopt : std::optional<QString>(nest.last().name);
        static const QStringList functionWords = {u"fn"_s, u"def"_s, u"func"_s, u"function"_s, u"fun"_s, u"Sub"_s, u"Function"_s};
        const bool isFunction = functionWords.contains(keyword);
        QString reachedBy;
        if (file.thirdParty) {
            reachedBy = u"third-party code"_s;
        } else if (file.rel.endsWith(u".d.ts"_s)) {
            // It describes code for whoever uses it; nothing calls it.
            reachedBy = u"declared in a type declaration file"_s;
        } else if (generated) {
            // A form designer's or a resource tool's output: its own callers
            // are written by the same tool, or by the compiler.
            reachedBy = u"generated code"_s;
        } else if (keyword == u"mod"_s || keyword == u"namespace"_s) {
            reachedBy = u"a module"_s;
        } else if (isTest) {
            reachedBy = u"a test, run by the test runner"_s;
        } else if (forTestsOnly) {
            reachedBy = u"built only for tests"_s;
        } else if (!throughOwner.isEmpty()) {
            reachedBy = throughOwner;
        } else if (name == u"main"_s || name == u"Main"_s || (isGo && name == u"init"_s)) {
            reachedBy = u"the program's entry point"_s;
        } else if (name.startsWith(u"__"_s) && name.endsWith(u"__"_s)) {
            reachedBy = u"a special method, called by the language"_s;
        } else if (name.startsWith(u'~')) {
            // A C++ destructor. Not in Kognit.
            reachedBy = u"a destructor, called when one goes away"_s;
        } else if ((name == u"New"_s && file.language == u"cs"_s) || (name == u"constructor"_s && script)
                   || (name == u"initialize"_s && file.language == u"rb"_s) || owner == name) {
            // Visual Basic's `Sub New`, JavaScript's `constructor`, Ruby's
            // `initialize` (not Kotlin's own `fun initialize()`).
            reachedBy = u"a constructor, called by making one"_s;
        } else if (annotated && isGdscript && !isFunction) {
            // `@export var font`: set in the scene, or in the editor's
            // inspector. Not in Kognit.
            reachedBy = u"exported: the scene or the editor may set it"_s;
        } else if (annotated && !isFunction && !TypeWords.contains(keyword)) {
            // A variable is set and read, not called.
            reachedBy = u"annotated: a framework may set or read it"_s;
        } else if (annotated) {
            reachedBy = u"annotated: a framework or a base class may call it"_s;
        } else if (const QStringView head = TypeWords.contains(keyword) ? source.left(source.indexOf(u'(')) : source;
                   hasWord(head, u"override") || hasWord(head, u"Overrides")) {
            // (For a class, only before its parameters: `data class X(override
            // val key: Long)` overrides nothing itself.)
            reachedBy = u"overrides a base method, called through the base"_s;
        } else if (hasWord(source, u"Handles")) {
            reachedBy = u"an event handler"_s;
        } else if (script && qualifier && name.startsWith(u"on"_s) && name.size() > 2 && name.at(2).unicode() < 0x80 && name.at(2).isLower()) {
            // `reader.onload = () => {…}`, `request.onsuccess = …`.
            reachedBy = u"an event handler, called by the browser"_s;
        } else if (keyword == u"object"_s && hasWord(source, u"companion")) {
            // Kotlin's `companion object`: its members are written
            // `Updater.takeUpdatingTo(…)`, through its class. Not in Kognit.
            reachedBy = owner ? u"the companion object of "_s + *owner + u", reached through it"_s : u"a companion object, reached through its class"_s;
        } else if (isQml && keyword == u"function"_s && name.size() > 2 && name.startsWith(u"on"_s) && name.at(2).isUpper()) {
            // A handler written as a function, in `Connections {}`.
            reachedBy = u"a signal handler, called by Qt"_s;
        } else if (isQml && keyword == u"property"_s && name.startsWith(u"cfg_"_s)) {
            // Plasma's settings dialog fills `cfg_<setting>` by its name.
            reachedBy = u"a setting, filled in by the settings dialog"_s;
        } else if (const QString why = CalledForYou::reason({file.rel, file.text, keyword, name, item.depth > 0}); !why.isEmpty()) {
            // A name a framework, an engine or a test runner calls for you.
            reachedBy = why;
        } else if (isGo && name.at(0).isUpper()) {
            reachedBy = u"exported from its package"_s;
        }
        // Whose method it is: the type it is nested in, else the one its own
        // name is written with; a GDScript file's functions belong to the
        // script.
        QStringList owners;
        if (owner) {
            owners = {*owner};
            // Kotlin's `fun CoroutineScope.eventsOf()` inside a class: called
            // on a CoroutineScope too.
            if (writtenOwner && *writtenOwner != *owner && file.language == u"java"_s) {
                owners.append(*writtenOwner);
            }
        } else if (writtenOwner) {
            owners = {*writtenOwner};
        } else if (isGdscript && (isFunction || keyword == u"var"_s || keyword == u"const"_s)) {
            // Its variables and constants too (`AppState.player`), which
            // the outline lists as Kognit's doesn't.
            owners = scriptNames;
        } else if (isQml && keyword != u"id"_s && keyword != u"component"_s && !qmlType.isEmpty()) {
            owners = {qmlType};
        }
        // A `CombatSystem` is usually held in a variable called
        // `combatSystem`: a file that says either may be using its methods.
        // (Not in QML, where an object is held by an id of any name.)
        if (!isQml && owners.size() == 1 && !owners.first().isEmpty() && owners.first().at(0).isUpper()) {
            owners.append(owners.first().left(1).toLower() + owners.first().mid(1));
        }
        // In JavaScript a function inside something (a class, or an object
        // written out as `{ load() {…} }`) is reached through that thing,
        // `api.load()`, whether or not the thing has a name to go by.
        const bool scriptMember = script && item.depth > 0;
        Form form = Form::Mention;
        if (keyword == u"macro_rules!"_s) {
            form = Form::Macro;
        } else if (keyword == u"mod"_s) {
            form = Form::Path;
        } else if (isFunction && (!owners.isEmpty() || onGlobal || scriptMember)) {
            // A method (or a GDScript function: a script is a class) is
            // called both ways, `name(…)` and `value.name(…)`.
            form = Form::AnyCall;
        } else if (isFunction) {
            form = Form::PlainCall;
        } else if (isGdscript && (keyword == u"var"_s || keyword == u"const"_s)) {
            form = Form::Variable;
        } else if ((keyword == u"val"_s || keyword == u"var"_s) && qualifier && file.language == u"java"_s) {
            form = Form::Member;
        }
        Def def;
        def.file = index;
        def.line = item.line;
        def.depth = item.depth;
        def.keyword = keyword;
        def.name = name;
        def.reachedBy = reachedBy;
        def.owners = owners;
        def.form = form;
        // At the top of a module: other files get it by importing it.
        def.inModule = module && item.depth == 0 && !qualifier;
        if (isFunction && !nest.isEmpty()) {
            def.bases = nest.last().bases;
        }
        // Python's `def put()` inside `def sheet()`: only `sheet` calls it.
        // (Not in JavaScript, where a function may hand back an object of
        // them.) Not in Kognit.
        def.fileLocal = inFunction && localFunctions.contains(file.language);
        if (def.fileLocal) {
            def.inside = rows.last().name;
        }
        if (isQml) {
            // An id names its object inside its own file only.
            def.fileLocal = keyword == u"id"_s;
            const QString capital = name.left(1).toUpper() + name.mid(1);
            if (keyword == u"signal"_s) {
                def.aliases = {u"on"_s + capital};
            } else if (keyword == u"property"_s) {
                def.aliases = {u"on"_s + capital + u"Changed"_s};
            }
        }
        if (isGdscript && keyword == u"class_name"_s) {
            // A script is also reached by its path, `preload(".../scene_script.gd")`.
            def.aliases = {QFileInfo(file.rel).completeBaseName()};
        }
        defs.append(def);
        rows.append({item.depth, isFunction, name});
        // A type or class opens a body of its own methods.
        if (TypeWords.contains(keyword)) {
            // A companion object's members belong to its class.
            const bool companion = keyword == u"object"_s && hasWord(source, u"companion") && !nest.isEmpty();
            // A TypeScript interface only describes: what it lists is
            // written, and called, on whatever implements it.
            nest.append({item.depth, companion ? nest.last().name : name, script && keyword == u"interface"_s ? u"an interface's member, implemented elsewhere"_s : QString(),
                         file.language == u"py"_s && keyword == u"class"_s ? pythonBases(source) : QStringList()});
        }
    }
    if (file.language == u"c"_s) {
        cppMembers(index, file, items, file.thirdParty ? u"third-party code"_s : generated ? u"generated code"_s : QString(), defs);
    }
    // The variables a module exports (`export const state = …`) are part of
    // what other files take from it, so they are mapped too. One that holds
    // a function is listed already.
    if (module) {
        for (const Imports::Value &value : module->values) {
            const bool listed = std::any_of(defs.cbegin() + first, defs.cend(), [&](const Def &d) {
                return d.line == value.line;
            });
            if (listed) {
                continue;
            }
            Def def;
            def.file = index;
            def.line = value.line;
            def.keyword = value.keyword;
            def.name = value.name;
            def.reachedBy = file.thirdParty ? u"third-party code"_s : QString();
            def.form = Form::Value;
            def.inModule = true;
            defs.append(def);
        }
    }
    // A QML file's own type, where its root object starts (`Item {`): other
    // files make one by writing its name, `TodoRow {`.
    if (isQml && !qmlType.isEmpty() && qmlType.at(0).isUpper()) {
        Def def;
        def.file = index;
        def.line = 1;
        for (qsizetype l = 0; l < lines.size(); ++l) {
            const QStringView text = trimStart(lines.at(l));
            if (!text.isEmpty() && text.at(0).isUpper() && text.contains(u'{') && !text.startsWith(u"import")) {
                def.line = int(l + 1);
                break;
            }
        }
        def.keyword = u"type"_s;
        def.name = qmlType;
        def.reachedBy = file.thirdParty ? u"third-party code"_s : QString();
        def.form = Form::Mention;
        defs.append(def);
    }
    // Back into line order, which the rest relies on.
    std::stable_sort(defs.begin() + first, defs.end(), [](const Def &a, const Def &b) {
        return a.line < b.line;
    });
}

// The types a file's variables and parameters are declared with, where the
// language writes them after the name (`var start: StartScreen`, `fun
// go(controller: AgentController)`, `x: Foo?`, `List<Foo>` as List) or
// makes one in place (`var x := Foo.new()`, `val x = Foo(…)`, Python's `x =
// Foo(…)`, Rust's `let x = Foo::new(…)`). Inside a function (`own` is the
// file's definitions) they count there only; a name declared with two types,
// or with none written (`val people = PixelPeople.default`), has none there.
// Not in Kognit.
//
// In GDScript and Python a variable declared with the engine's or a
// library's type (`var scene: Control`) often holds one of the project's
// own scripts built on it, so only the project's own types (in `projectNames`)
// are kept there. `Variant`, `Any` and `Object` say nothing anywhere.
DeclaredTypes declaredTypes(const FileEntry &file, const QList<Def> &own, const std::map<QString, QList<int>> &projectNames)
{
    const QString &language = file.language;
    const bool typescript = file.rel.endsWith(u".ts"_s) || file.rel.endsWith(u".tsx"_s);
    const bool written = language == u"gd"_s || language == u"py"_s || language == u"java"_s || language == u"swift"_s || language == u"rs"_s
        || typescript;
    // Java's own (`Foo x`) puts the type first: not read here.
    const bool kotlin = file.rel.endsWith(u".kt"_s) || file.rel.endsWith(u".kts"_s);
    if (!written || (language == u"java"_s && !kotlin)) {
        return {};
    }
    const bool python = language == u"py"_s;
    static const QRegularExpression annotated(uR"re(\b([a-z_]\w*)\s*:\s*([A-Z]\w*))re"_s);
    static const QRegularExpression made(uR"re(\b(?:var|val|let)\s+(?:mut\s+)?([a-z_]\w*)\s*:?=\s*([A-Z]\w*)\s*(?:\.new\s*|::new\s*)?\()re"_s);
    static const QRegularExpression madePython(uR"re(^\s*(?:self\.)?([a-z_]\w*)\s*=\s*([A-Z]\w*)\()re"_s, QRegularExpression::MultilineOption);
    // Any declaration, typed or not.
    static const QRegularExpression declared(uR"re(\b(?:var|val|let|const)\s+(?:mut\s+)?([a-z_]\w*))re"_s);
    static const QRegularExpression assigned(uR"re(^\s*(?:self\.)?([a-z_]\w*)\s*=(?!=))re"_s, QRegularExpression::MultilineOption);
    const QString text = lex(file.text, language).text;

    // The innermost function each line is in (-1: none), from the
    // definitions: a function runs to the next one no deeper.
    QList<int> lineStarts{0};
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == u'\n') {
            lineStarts.append(int(i + 1));
        }
    }
    struct Span {
        int first;
        int last;
    };
    QList<Span> spans;
    QList<int> inFunction(lineStarts.size() + 1, -1);
    for (qsizetype d = 0; d < own.size(); ++d) {
        if (!own.at(d).isFunction()) {
            continue;
        }
        int last = int(lineStarts.size());
        for (qsizetype e = d + 1; e < own.size(); ++e) {
            if (own.at(e).depth <= own.at(d).depth) {
                last = own.at(e).line - 1;
                break;
            }
        }
        const Span span{own.at(d).line, last};
        if (span.first < 1 || span.last < span.first) {
            continue;
        }
        // Nested functions come later, and overwrite their lines.
        for (int l = span.first; l <= span.last && l < inFunction.size(); ++l) {
            inFunction[l] = int(spans.size());
        }
        spans.append(span);
    }
    const auto lineAt = [&](qsizetype offset) {
        return int(std::upper_bound(lineStarts.cbegin(), lineStarts.cend(), int(offset)) - lineStarts.cbegin());
    };
    // Python's `self.x = …` is the object's, whichever method says it.
    const auto scopeOf = [&](qsizetype offset) {
        if (python && offset >= 5 && QStringView(text).mid(offset - 5, 5) == u"self.") {
            return -1;
        }
        const int line = lineAt(offset);
        return line < inFunction.size() ? inFunction.at(line) : -1;
    };

    static const QSet<QString> anything = {u"Variant"_s, u"Any"_s, u"AnyObject"_s, u"Object"_s, u"Dynamic"_s};
    const bool dynamic = language == u"gd"_s || python;
    // By scope (-1: the file), each name's type, or empty.
    QHash<int, QHash<QString, QString>> found;
    const auto note = [&](int scope, const QString &name, QString type) {
        if (anything.contains(type) || (dynamic && projectNames.find(type) == projectNames.cend())) {
            type.clear();
        }
        QHash<QString, QString> &types = found[scope];
        const auto known = types.constFind(name);
        types.insert(name, known != types.cend() && *known != type ? QString() : type);
    };
    QSet<qsizetype> typed;
    for (const QRegularExpression *pattern : {&annotated, &made, &madePython}) {
        if (pattern == &madePython && !python) {
            continue;
        }
        for (auto match = pattern->globalMatch(text); match.hasNext();) {
            const QRegularExpressionMatch m = match.next();
            typed.insert(m.capturedStart(1));
            note(scopeOf(m.capturedStart(1)), m.captured(1), m.captured(2));
        }
    }
    // Declared with no type written: nothing is known of it there. Not
    // Python's `self.x = None`, which comes before what it will hold.
    for (auto match = (python ? assigned : declared).globalMatch(text); match.hasNext();) {
        const QRegularExpressionMatch m = match.next();
        const int scope = scopeOf(m.capturedStart(1));
        if (!typed.contains(m.capturedStart(1)) && !(python && scope < 0)) {
            note(scope, m.captured(1), QString());
        }
    }

    DeclaredTypes types;
    for (auto scope = found.cbegin(); scope != found.cend(); ++scope) {
        for (auto name = scope->cbegin(); name != scope->cend(); ++name) {
            if (scope.key() < 0) {
                if (!name.value().isEmpty()) {
                    types.file.insert(name.key(), name.value());
                }
            } else {
                const Span &span = spans.at(scope.key());
                types.functions[name.key()].append({span.first, span.last, name.value()});
            }
        }
    }
    // A name no function gives a type, and the file none either, says
    // nothing to look up.
    types.functions.removeIf([&](const QHash<QString, QList<DeclaredTypes::In>>::iterator it) {
        return !types.file.contains(it.key()) && std::all_of(it.value().cbegin(), it.value().cend(), [](const DeclaredTypes::In &in) {
            return in.type.isEmpty();
        });
    });
    return types;
}

// How often each of `names` appears in the file, by how it is written.
// Whether `def` is a C++ class's Q_PROPERTY (cppMembers).
bool cppProperty(const Def &def)
{
    return def.keyword == u"Q_PROPERTY"_s;
}

// Whether a word written so in `file` is set aside (Count::aside): a C or
// C++ declaration, or a name in a test's string.
bool setAside(const FileEntry &file, Follow follow)
{
    return follow == Follow::Declared || (follow == Follow::Named && file.testData);
}

// Lines inside a JavaScript `import` or `export { … }` list are left out: a
// name written there is brought in or handed on, not used. A name on its own
// definition line is left out too, once: `fn load(` reads like a call of
// `load`, and is not one. `own` is the file's definitions.
QHash<QString, Count> countWords(const FileEntry &file, const QSet<QString> &names, const QList<Def> &own,
                                 QHash<QString, QHash<QString, Count>> &qualified)
{
    QHash<QString, Count> counts;
    // The lines that define something, and which of the definitions (by
    // place in `own`) have had their name passed over already.
    QSet<int> defining;
    for (const Def &d : own) {
        defining.insert(d.line);
    }
    QSet<qsizetype> passed;
    eachWord(file.text, file.comment, file.language, file.types, [&](QStringView view, int line, bool dotted, Follow follow, QStringView qualifier) {
        const QString word = view.toString();
        if (!names.contains(word) || file.listsNamesAt(line)) {
            return;
        }
        if (defining.contains(line)) {
            for (qsizetype which = 0; which < own.size(); ++which) {
                if (own.at(which).line == line && own.at(which).name == word) {
                    // Only the first time.
                    if (!passed.contains(which)) {
                        passed.insert(which);
                        return;
                    }
                    break;
                }
            }
        }
        const auto add = [&](Count &count) {
            if (setAside(file, follow)) {
                ++count.aside;
                return;
            }
            ++count.mentions;
            if (!dotted) {
                ++count.plainMentions;
            }
            if (follow == Follow::Named) {
                ++count.named;
            }
            if (follow == Follow::Call) {
                ++(dotted ? count.dotCalls : count.plainCalls);
            } else if (follow == Follow::Macro) {
                ++count.macros;
            } else if (follow == Follow::Path) {
                ++count.paths;
            }
        };
        add(counts[word]);
        if (!qualifier.isEmpty()) {
            add(qualified[word][qualifier.toString()]);
        }
    });
    return counts;
}

// The lines of `file` where `name` is written in a way `isUse` accepts (it
// is told whether the name follows a `.`, what follows it, and the type's
// name written in front), each once (and, as in countWords, not in a list
// of imported names).
//
// `defining` is the lines of the file's definitions named `name`: there the
// name is passed over once, as countWords does, so `override fun stop() =
// controller.stop()` still lists its call.
template<typename IsUse>
QList<int> linesWith(const FileEntry &file, const QString &name, IsUse isUse, const QStringList &aliases = {}, QSet<int> defining = {})
{
    QList<int> lines;
    eachWord(file.text, file.comment, file.language, file.types, [&](QStringView word, int line, bool dotted, Follow follow, QStringView qualifier) {
        if (word == name && defining.remove(line)) {
            return;
        }
        if (setAside(file, follow)) {
            return;
        }
        const bool written = (word == name && isUse(dotted, follow, qualifier)) || (!aliases.isEmpty() && aliases.contains(word.toString()));
        if (written && !file.listsNamesAt(line) && (lines.isEmpty() || lines.last() != line)) {
            lines.append(line);
        }
    });
    return lines;
}

// The path of `path` inside `root`, with '/' between the parts.
QString displayRel(const QString &root, const QString &path)
{
    return QDir(root).relativeFilePath(path).replace(u'\\', u'/');
}

void walkPaths(const QString &dir, QStringList &out)
{
    QDir folder(dir);
    const QFileInfoList entries = folder.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QFileInfo &entry : entries) {
        const QString name = entry.fileName();
        // A link may lead out of the project, into another one, or round in
        // a circle.
        if (name.startsWith(u'.') || entry.isSymLink()) {
            continue;
        }
        if (entry.isDir()) {
            if (!SkipDirs.contains(name)) {
                walkPaths(entry.filePath(), out);
            }
        } else {
            out.append(entry.filePath());
        }
    }
}

// The project's files: those git tracks or would track, so that what
// .gitignore leaves out (build output, vendored code, scratch copies) is not
// counted as the project's code. Outside a repository, or without git, every
// file under the folder but the usual noise.
QStringList projectFiles(const QString &root)
{
    QProcess git;
    // Tracked files and untracked ones that are not ignored; `-z` ends each
    // name with a NUL, so odd names come through whole.
    git.start(u"git"_s, {u"-C"_s, root, u"ls-files"_s, u"--cached"_s, u"--others"_s, u"--exclude-standard"_s, u"-z"_s});
    if (git.waitForFinished(30000) && git.exitStatus() == QProcess::NormalExit && git.exitCode() == 0) {
        const QByteArray listed = git.readAllStandardOutput();
        if (!listed.isEmpty()) {
            QStringList paths;
            const QDir dir(root);
            for (const QByteArray &name : listed.split('\0')) {
                if (name.isEmpty()) {
                    continue;
                }
                const QString path = dir.filePath(QString::fromUtf8(name));
                // A file deleted but not yet committed is still listed. A
                // link may lead out of the project.
                if (const QFileInfo info(path); info.isFile() && !info.isSymLink()) {
                    paths.append(path);
                }
            }
            return paths;
        }
    }
    QStringList paths;
    walkPaths(root, paths);
    return paths;
}

// One value that changes when any of `paths` is added, removed, resized or
// written: a hash of each file's path, size and modification time. Far
// cheaper than reading the files, and enough to know a kept map is still
// true.
QByteArray fingerprint(const QStringList &paths)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for (const QString &path : paths) {
        const QFileInfo info(path);
        hash.addData(path.toUtf8());
        hash.addData(QByteArray(QByteArray::number(info.size()) + ' ' + QByteArray::number(info.lastModified().toMSecsSinceEpoch()) + '\n'));
    }
    return hash.result();
}

// ---- Where a definition ends -------------------------------------------
// Not in Kognit. The outline sees where a definition starts; its answers
// give the last line too ("lines 120-188"), so an agent can read just that
// range. Read when asked, a file at a time, not when the map is built.

// How many lines a definition's first part (up to the `{` or `:` that
// opens its body, or the `;` that ends it) may take before the end is
// guessed instead.
constexpr int MaxHeaderLines = 16;

// Whether `word` starts `text`, as a whole word.
bool startsWithWord(QStringView text, QStringView word)
{
    return text.startsWith(word) && (text.size() == word.size() || !isWordChar(text.at(word.size())));
}

// Whether a header that ended a line with its brackets closed (`previous`,
// trimmed) goes on in the next line (`next`, trimmed): a body's `{` on a
// line of its own, a C++ initializer list's `:`, Rust's `where`, a return
// type, or a line that ends half-way (`=`, `,`, `=>`).
bool headerGoesOn(QStringView previous, QStringView next)
{
    for (const QStringView end : {u",", u"(", u"=", u"=>", u"->", u":", u"+", u"&&", u"||", u".", u"?", u"\\", u"|"}) {
        if (previous.endsWith(end)) {
            return true;
        }
    }
    if (previous == u"where" || previous.endsWith(u" where")) {
        return true;
    }
    for (const QStringView start : {u"{", u":", u",", u"->", u"=>", u"=", u".", u"?", u"&&", u"||", u"|"}) {
        if (next.startsWith(start)) {
            return true;
        }
    }
    for (const QStringView word : {u"where", u"noexcept", u"override", u"throws", u"requires", u"extends", u"implements"}) {
        if (startsWithWord(next, word)) {
            return true;
        }
    }
    return false;
}

// Where each definition of one file ends: its last line. The file is lexed
// (comments blanked, strings marked) on the first ask, once.
// - Languages with braces (those whose comments start `//`): the `}` that
//   closes the first `{` outside brackets, or a `;` before any (a
//   declaration), or the header's own last line when neither comes before
//   the next definition (`type Celsius float64`, `fun f() = 1`).
// - Python and GDScript: the last line indented deeper than the
//   definition's first, after its header (once its brackets close); none
//   for `var x = 5`.
// - Ruby, Lua, Elixir, Julia and Crystal: the `end` at its own
//   indentation, or its last line deeper when it has none.
// - Anything else, and whatever the rules above misread (a `}` the
//   definition never opened, a body that runs past the next definition no
//   deeper than it): the line before that next definition, less the blank
//   lines, comments and attributes above it.
class Ends
{
public:
    Ends(const FileEntry &file, const QList<Def> &defs)
        : m_file(file)
        , m_defs(defs)
    {
    }
    Ends(const Ends &) = delete;
    Ends &operator=(const Ends &) = delete;

    // The last line of `defs[id]`, a definition of this file: never before
    // its first.
    int of(int id)
    {
        read();
        const Def &def = m_defs.at(id);
        const int count = int(m_lines.size());
        // The next definition (inside this one or not), and the next that
        // is no deeper, which this one can't run past.
        int next = count + 1;
        int boundary = count + 1;
        for (int j = id + 1; j < m_file.defsEnd; ++j) {
            const Def &d = m_defs.at(j);
            if (d.line <= def.line) {
                continue;
            }
            next = std::min(next, d.line);
            if (d.depth <= def.depth) {
                boundary = d.line;
                break;
            }
        }
        int end = 0;
        const QString ext = extensionOf(m_file.rel);
        if (m_file.comment == u"//"_s) {
            end = braces(def, next);
            // A C++ namespace's contents aren't indented, so the outline
            // puts them at its depth; a QML file's own type (its root
            // object) is put there by the map.
            const bool holdsItsDepth = def.keyword == u"namespace"_s || (m_file.language == u"qml"_s && def.keyword == u"type"_s);
            if (end >= boundary && !holdsItsDepth) {
                end = 0;
            }
        } else if (m_file.language == u"py"_s || m_file.language == u"gd"_s) {
            end = indented(def);
            if (end >= boundary) {
                end = 0;
            }
        } else if (ext == u"rb"_s || ext == u"lua"_s || ext == u"ex"_s || ext == u"exs"_s || ext == u"jl"_s || ext == u"cr"_s) {
            end = keywordEnd(def);
        }
        if (end <= 0) {
            end = guessed(def, boundary);
        }
        return std::max(end, def.line);
    }

    // Line `line` (1-based) for the name's answer: as written, less its
    // comments (blanked by the lexer, or cut at the file's marker in a
    // language it doesn't lex). `opens` gets how many `(` and `[` it
    // leaves open, counting neither those in a string nor a character
    // (`'('`). Empty past the end. Not in Kognit.
    QString shown(int line, int *opens)
    {
        read();
        *opens = 0;
        if (line < 1 || line > m_lines.size()) {
            return {};
        }
        QStringView text = m_lines.at(line - 1);
        if (!m_lexedLanguage) {
            text = withoutComment(text, m_file.comment);
        }
        for (qsizetype c = 0; c < text.size(); ++c) {
            const QChar ch = text.at(c);
            const bool opening = ch == u'(' || ch == u'[';
            if (!opening && ch != u')' && ch != u']') {
                continue;
            }
            const bool quoted = c > 0 && c + 1 < text.size() && text.at(c - 1) == u'\'' && text.at(c + 1) == u'\'';
            if (!quoted && isCode(line, c)) {
                *opens += opening ? 1 : -1;
            }
        }
        return text.toString();
    }

private:
    const FileEntry &m_file;
    const QList<Def> &m_defs;
    bool m_read = false;
    // Whether lex() blanked the comments (not for every language).
    bool m_lexedLanguage = false;
    Lexed m_lexed;
    // The lexed text's lines, and where each starts in it; the text's own.
    QList<QStringView> m_lines;
    QList<qsizetype> m_starts;
    QList<QStringView> m_written;

    void read()
    {
        if (m_read) {
            return;
        }
        m_read = true;
        const bool lexed = m_file.comment == u"//"_s || m_file.language == u"py"_s || m_file.language == u"gd"_s;
        m_lexedLanguage = lexed;
        m_lexed = lexed ? lex(m_file.text, m_file.language) : Lexed{m_file.text, QByteArray()};
        m_lines = linesOf(m_lexed.text);
        m_written = linesOf(m_file.text);
        qsizetype start = 0;
        for (qsizetype l = 0; l < m_lines.size(); ++l) {
            m_starts.append(start);
            const qsizetype newline = m_lexed.text.indexOf(u'\n', start);
            start = newline < 0 ? m_lexed.text.size() : newline + 1;
        }
    }

    // Line `line` (1-based) as lexed, or empty past the end.
    QStringView lineAt(int line) const
    {
        return line >= 1 && line <= m_lines.size() ? m_lines.at(line - 1) : QStringView();
    }

    // Whether the character at `column` of `line` is code, not inside a
    // string. A position past the marks (or a file with none) is code.
    bool isCode(int line, qsizetype column) const
    {
        const qsizetype at = m_starts.at(line - 1) + column;
        return m_lexed.marks.isEmpty() || at < 0 || at >= m_lexed.marks.size() || m_lexed.marks.at(at) == Code;
    }

    // Whether `line` starts inside a multi-line string (its line break
    // before it is marked as the string's).
    bool startsInString(int line) const
    {
        const qsizetype at = m_starts.at(line - 1) - 1;
        return !m_lexed.marks.isEmpty() && at >= 0 && at < m_lexed.marks.size() && m_lexed.marks.at(at) != Code;
    }

    int braces(const Def &def, int next)
    {
        const bool cFamily = m_file.language == u"c"_s;
        // What is open: '(' for a bracket, '{' for a brace inside the
        // header (a default value's lambda, an initializer), 'B' for the
        // body's own.
        QList<char> open;
        bool opened = false;
        // In C or C++, after a constructor's `) :`, `b{2}` initializes.
        bool initializers = false;
        // A `:` outside brackets (`class A : public B,`): a `,` at a line's
        // end then carries the header on. Without one, it ends an item of a
        // list, an enum's value.
        bool colon = false;
        QChar lastCode;
        int lastHeaderLine = def.line;
        // Where `'` quotes a character (`'{'`), which the lexer steps over
        // but leaves marked as code, as lex() tells them apart.
        const QString &language = m_file.language;
        const bool quotesChars = !(language == u"js"_s || language == u"qml"_s || language == u"php"_s || language == u"dart"_s);
        for (int l = def.line; l <= m_lines.size(); ++l) {
            const QStringView line = lineAt(l);
            const QStringView trimmed = line.trimmed();
            if (!opened && l > def.line) {
                if (l >= next || l - def.line >= MaxHeaderLines) {
                    return l >= next && open.isEmpty() ? lastHeaderLine : 0;
                }
                if (cFamily && trimmed.startsWith(u'#')) {
                    continue; // `#ifdef`: no part of it
                }
                if (trimmed.isEmpty() && !m_written.at(l - 1).trimmed().isEmpty()) {
                    continue; // a comment (lexing blanked it)
                }
                if (open.isEmpty()) {
                    const QStringView previous = lineAt(lastHeaderLine).trimmed();
                    if (trimmed.isEmpty() || (previous.endsWith(u',') && !colon)) {
                        return lastHeaderLine; // all on the lines above
                    }
                    if (!headerGoesOn(previous, trimmed)) {
                        return lastHeaderLine;
                    }
                }
            }
            for (qsizetype c = 0; c < line.size(); ++c) {
                const QChar ch = line.at(c);
                if (ch.isSpace() || !isCode(l, c)) {
                    continue;
                }
                if (ch == u'\'' && quotesChars) {
                    // `'x'`, `'\n'`; not Rust's `'a` or C++'s `1'000`.
                    if (c + 1 < line.size() && line.at(c + 1) == u'\\') {
                        const qsizetype close = line.indexOf(u'\'', c + 3); // `'\''` too
                        if (close > 0 && close - c < 12) {
                            c = close;
                        }
                    } else if (c + 2 < line.size() && line.at(c + 2) == u'\'') {
                        c += 2;
                    }
                    continue;
                }
                if (ch == u'(' || ch == u'[') {
                    open.append('(');
                } else if (ch == u')' || ch == u']') {
                    if (!open.isEmpty() && open.last() == '(') {
                        open.removeLast();
                    }
                } else if (ch == u'{') {
                    const bool initializer = initializers && c > 0 && isWordChar(line.at(c - 1));
                    if (!opened && open.isEmpty() && !initializer) {
                        opened = true;
                        open.append('B');
                    } else {
                        open.append('{');
                    }
                } else if (ch == u'}') {
                    while (!open.isEmpty() && open.last() == '(') {
                        open.removeLast(); // a bracket misread (in a regular expression)
                    }
                    if (open.isEmpty()) {
                        return 0; // closes what was open before the definition: misread
                    }
                    if (open.takeLast() == 'B') {
                        return l;
                    }
                } else if (ch == u';' && !opened && open.isEmpty()) {
                    return l;
                } else if (ch == u':' && !opened && open.isEmpty() && (c + 1 == line.size() || line.at(c + 1) != u':') && lastCode != u':') {
                    colon = true;
                    initializers = initializers || (cFamily && lastCode == u')');
                }
                lastCode = ch;
            }
            if (!opened && !trimmed.isEmpty()) {
                lastHeaderLine = l;
            }
        }
        return 0; // never closed
    }

    int indented(const Def &def)
    {
        // The header: until its brackets close.
        int brackets = 0;
        int l = def.line;
        for (;; ++l) {
            if (l > m_lines.size() || l - def.line >= MaxHeaderLines) {
                return 0;
            }
            const QStringView line = lineAt(l);
            for (qsizetype c = 0; c < line.size(); ++c) {
                if (!isCode(l, c)) {
                    continue;
                }
                const QChar ch = line.at(c);
                brackets += (ch == u'(' || ch == u'[' || ch == u'{') ? 1 : (ch == u')' || ch == u']' || ch == u'}') ? -1 : 0;
            }
            if (brackets <= 0) {
                break;
            }
        }
        // The body: the lines after it indented deeper than its first line
        // (none for `var x = 5` or `def f(): return 1`),
        // or inside a string opened there (a docstring's lines). Not its
        // brackets: an f-string's `{…}` may hold a string the lexer reads as
        // code (`{s.startswith('[')}`), and a body's lines are indented
        // anyway.
        const int own = indentOf(lineAt(def.line));
        int end = l;
        for (int k = l + 1; k <= m_lines.size(); ++k) {
            const QStringView line = lineAt(k);
            if (line.trimmed().isEmpty()) {
                continue; // blank, or a comment (blanked)
            }
            if (!startsInString(k) && indentOf(line) <= own) {
                break;
            }
            end = k;
        }
        return end;
    }

    // Ruby's, Lua's, Elixir's, Julia's and Crystal's `end`: the first line
    // back at the definition's own indentation, if it's an `end`. Anything
    // else there, or left of it, ends one that has no `end` of its own
    // (`def f; 1; end`, Ruby's `def x = 5`) on its last line deeper.
    int keywordEnd(const Def &def) const
    {
        const int own = indentOf(lineAt(def.line));
        int last = def.line;
        for (int k = def.line + 1; k <= m_lines.size(); ++k) {
            const QStringView line = withoutComment(lineAt(k), m_file.comment);
            const QStringView text = trimStart(line);
            if (text.isEmpty()) {
                continue;
            }
            const int indent = indentOf(line);
            if (indent > own) {
                last = k;
                continue;
            }
            return indent == own && startsWithWord(text, u"end") ? k : last;
        }
        return last;
    }

    // The line before `boundary`, less the blank lines, comments and
    // attributes (`@Test`, `#[test]`) that belong to what comes there.
    int guessed(const Def &def, int boundary) const
    {
        const QString &marker = m_file.comment;
        int end = std::min(boundary - 1, int(m_lines.size()));
        while (end > def.line) {
            // As lexed, a comment is blank; as written, it starts with its
            // marker (in a language not lexed).
            const QStringView text = trimStart(lineAt(end));
            const QStringView written = trimStart(m_written.at(end - 1));
            if (text.isEmpty() || (!marker.isEmpty() && written.startsWith(marker)) || written.startsWith(u"/*") || written.startsWith(u'*')
                || written.startsWith(u'@') || written.startsWith(u"#[")) {
                --end;
                continue;
            }
            break;
        }
        return end;
    }
};


// ---- What extends a type, by name (not in Kognit) -------------------------

// One thing found extending a type, or implementing a trait, by name: a
// class or struct naming it among its bases, a Rust `impl Shape for
// Circle`, a GDScript script's `extends`, a QML file built on it.
struct Extender {
    int file = 0;
    int line = 0;
    // As shown: "class Circle", "impl Shape for Circle", "script hero.gd".
    QString label;
    // Its own name, which what extends it in turn writes, and its methods'
    // owners have: "Circle". Empty for a GDScript script without a
    // `class_name`, which only its path names.
    QString name;
    // A GDScript script's path, for `extends "res://scenes/hero.gd"`.
    QString path;
    // The base it extends, when that isn't the type asked about: found
    // through it, `depth` steps away (0 for one that extends it directly).
    QString through;
    int depth = 0;
};

// At most this many are looked for, and shown.
constexpr qsizetype MaxExtenders = 30;

// Whether a class's header, from just after its own name (`afterName`),
// names `base` among what it extends. Type parameters and a primary
// constructor's brackets right after the name are stepped over (`<T: Ord>`,
// Kotlin's `(val x: Base)`); the bases are what follows a `:`, `extends`,
// `implements` or `with`, before any `where`. A base counts by its last part
// (`ns::Shape`, `pkg.Shape`), not as a qualifier (`Shape::Inner`), and not
// as a type argument (`QList<Shape>`).
bool namesBase(QStringView afterName, const QString &base)
{
    qsizetype at = 0;
    while (true) {
        while (at < afterName.size() && afterName.at(at).isSpace()) {
            ++at;
        }
        if (at >= afterName.size() || (afterName.at(at) != u'<' && afterName.at(at) != u'(')) {
            break;
        }
        const QChar open = afterName.at(at);
        const QChar close = open == u'<' ? u'>' : u')';
        int depth = 0;
        for (; at < afterName.size(); ++at) {
            if (afterName.at(at) == open) {
                ++depth;
            } else if (afterName.at(at) == close && --depth == 0) {
                ++at;
                break;
            }
        }
        if (depth != 0) {
            return false;
        }
    }
    // The first marker of the bases, as a word or a `:`.
    qsizetype start = -1;
    for (qsizetype i = at; i < afterName.size() && start < 0; ++i) {
        const QChar c = afterName.at(i);
        if (c == u':') {
            start = i + 1;
            continue;
        }
        if (!isWordChar(c) || (i > 0 && isWordChar(afterName.at(i - 1)))) {
            continue;
        }
        qsizetype end = i;
        while (end < afterName.size() && isWordChar(afterName.at(end))) {
            ++end;
        }
        const QStringView word = afterName.sliced(i, end - i);
        if (word == u"where") {
            return false;
        }
        if (word == u"extends" || word == u"implements" || word == u"with") {
            start = end;
        }
        i = end - 1;
    }
    if (start < 0) {
        return false;
    }
    // The bases' words outside brackets.
    int depth = 0;
    for (qsizetype i = start; i < afterName.size(); ++i) {
        const QChar c = afterName.at(i);
        if (c == u'<' || c == u'(' || c == u'[') {
            ++depth;
        } else if (c == u'>' || c == u')' || c == u']') {
            --depth;
        }
        if (depth != 0 || !isWordChar(c) || (i > 0 && isWordChar(afterName.at(i - 1)))) {
            continue;
        }
        qsizetype end = i;
        while (end < afterName.size() && isWordChar(afterName.at(end))) {
            ++end;
        }
        if (afterName.sliced(i, end - i) == base) {
            const QStringView after = trimStart(afterName.sliced(end));
            if (!after.startsWith(u"::") && !(after.startsWith(u'.') && after.size() > 1 && isWordChar(after.at(1)))) {
                return true;
            }
        }
        i = end - 1;
    }
    return false;
}

// The type an `impl` line implements a trait for, and the trait's last
// name: `impl<T: Debug> fmt::Display for Tree<T> {` gives ("Display",
// "Tree"). Empty unless it implements a trait.
std::pair<QString, QString> implTraitFor(QStringView line)
{
    QStringView rest = trimStart(line);
    if (rest.startsWith(u"unsafe ")) {
        rest = trimStart(rest.sliced(7));
    }
    if (!rest.startsWith(u"impl") || (rest.size() > 4 && isWordChar(rest.at(4)))) {
        return {};
    }
    QStringView header = rest.sliced(4);
    if (const qsizetype brace = header.indexOf(u'{'); brace >= 0) {
        header = header.left(brace);
    }
    const qsizetype forAt = header.lastIndexOf(u" for ");
    if (forAt < 0) {
        return {};
    }
    // The trait: after the impl's own `<…>`, up to its own.
    QStringView trait = trimStart(header.left(forAt));
    if (trait.startsWith(u'<')) {
        int depth = 0;
        qsizetype i = 0;
        for (; i < trait.size(); ++i) {
            depth += trait.at(i) == u'<' ? 1 : trait.at(i) == u'>' ? -1 : 0;
            if (depth == 0) {
                break;
            }
        }
        trait = trimStart(trait.sliced(std::min(i + 1, trait.size())));
    }
    if (const qsizetype angle = trait.indexOf(u'<'); angle >= 0) {
        trait = trait.left(angle);
    }
    trait = trait.trimmed();
    trait = trait.sliced(trait.lastIndexOf(u':') + 1);
    return {trait.toString(), implType(header)};
}

} // namespace

struct CodeMap::Data {
    QList<FileEntry> files;
    QList<Def> defs;
    // Definitions by name: places in defs. Ordered, so lists of names come
    // out in the same order every time.
    std::map<QString, QList<int>> byName;
    // Files left out for their size, or because the limit was reached: what
    // they use is not seen, which every answer has to say.
    QStringList skipped;
    // Each file's place in files, by its path.
    QHash<QString, int> byPath;

    static Data read(const QString &root, const QStringList &paths);
    static Data fromFiles(QList<FileEntry> files, const QStringList &skipped);
    // The scripts a project's Markdown names (`python3 tools/fonts.py`), by
    // file name: they are run by hand, not imported.
    QSet<QString> namedInDocs;
    // The Markdown itself, for blast_radius (CodeMap::docs): each file's
    // path and text, in the order read. Not in Kognit.
    QList<std::pair<QString, QString>> docs;
    void markWhatEntryPointsExport();

    Reach reach(const Def &def, int user) const;
    bool mayTie(int home, int user) const;
    bool outOfSight(const Def &def, int user) const;
    bool sees(int user, const Def &def) const;
    std::optional<std::pair<QString, Form>> writtenAs(const Def &def, int file) const;
    quint32 usesIn(const Def &def, int file) const;
    quint32 aliasUses(const Def &def, int file) const;
    bool foreign(const Def &def, QStringView qualifier) const;
    bool definesOwn(const Def &def, int file, const QString &word) const;
    QSet<int> definingLines(int file, const QString &name) const;
    quint32 counted(const Def &def, int file, const QString &word, Form form, bool naming = false) const;
    quint32 usesOf(const Def &def) const;
    quint32 namedElsewhere(const Def &def) const;
    quint32 passedByName(const Def &def) const;
    QList<int> notImported() const;
    QList<int> suspects() const;
    QString skippedNote() const;
    QString summary() const;

    // The definitions `asked` names, or the sentence saying none does.
    std::optional<QList<int>> definitionsNamed(const QString &asked, QString *error) const;
    NameReport reportOf(const QList<int> &ids) const;
    QString aboutName(const QString &asked, const QString &notFound) const;
    QString definedAt(const QList<int> &ids, bool firstLines = false) const;
    // What extends the types among `ids`, by name, then what extends those
    // in turn; and what overrides the methods among them, in those. Not in
    // Kognit.
    QList<Extender> extendersOf(const QList<int> &ids) const;
    QList<int> overridersOf(const QList<int> &ids, const QList<Extender> &extenders) const;
    QString extendersText(const QList<int> &ids) const;
    QString aboutImplementations(const QString &asked, const QString &notFound) const;
    bool defines(const QString &asked) const;
    CodeMap::NameBrief briefAboutName(const QString &asked) const;
    QList<std::pair<int, QList<int>>> namedWithoutACall(const QList<int> &ids) const;
    int functionAt(int file, const QList<QStringView> &lines, int line) const;
    QList<Callee> callsOf(const Def &def) const;
    std::optional<FileReport> fileReport(const QString &rel) const;
    QString aboutFile(const QString &rel, int fromLine, int toLine) const;
    QString unusedReport(const QString &under) const;
};

namespace
{
// A GDScript function that its script shares with a project script it
// extends (`class_name StartHome` … `extends SceneView`) overrides that
// one, and the base's own `_camera_size()` calls reach it. GDScript writes
// no `override`, as Kotlin does. Not in Kognit.
void markGdscriptOverrides(const QList<FileEntry> &files, const QHash<QString, int> &byPath, QList<Def> &defs)
{
    static const QRegularExpression className(uR"re(^class_name\s+(\w+))re"_s, QRegularExpression::MultilineOption);
    static const QRegularExpression extendsLine(uR"re(^(?:class_name\s+\w+\s+)?extends\s+(?:"(?:res://)?([^"]+)"|([A-Za-z_]\w*)))re"_s,
                                                QRegularExpression::MultilineOption);
    QHash<QString, int> byClassName;
    for (qsizetype f = 0; f < files.size(); ++f) {
        if (files.at(f).rel.endsWith(u".gd"_s)) {
            if (const auto found = className.match(files.at(f).text); found.hasMatch()) {
                byClassName.insert(found.captured(1), int(f));
            }
        }
    }
    if (byClassName.isEmpty() && byPath.isEmpty()) {
        return;
    }
    // An inner class's own `extends` (`class Watched extends Builder:`).
    static const QRegularExpression innerExtends(uR"re(^\s*class\s+\w+\s+extends\s+(?:"(?:res://)?([^"]+)"|([A-Za-z_]\w*)))re"_s);
    // The project script an `extends` names, if it is one.
    const auto named = [&](const QRegularExpressionMatch &found) -> int {
        if (!found.hasMatch()) {
            return -1;
        }
        if (!found.captured(1).isEmpty()) {
            return byPath.value(found.captured(1), -1);
        }
        return byClassName.value(found.captured(2), -1);
    };
    // The project script `f` extends, if it is one.
    const auto base = [&](int f) -> int {
        return named(extendsLine.match(files.at(f).text));
    };
    // `first` and the scripts it extends in turn.
    const auto chain = [&](int first, int self) {
        QList<int> ancestors;
        for (int up = first; up >= 0 && up != self && !ancestors.contains(up) && ancestors.size() < 16; up = base(up)) {
            ancestors.append(up);
        }
        return ancestors;
    };
    // Marks the functions in defs [begin, end) at `depth` that one of the
    // `ancestors` also has.
    const auto mark = [&](int begin, int end, int depth, const QList<int> &ancestors) {
        for (int d = begin; d < end && !ancestors.isEmpty(); ++d) {
            Def &def = defs[d];
            if (def.depth != depth || def.keyword != u"func"_s || !def.reachedBy.isEmpty()) {
                continue;
            }
            for (const int up : ancestors) {
                const FileEntry &ancestor = files.at(up);
                const bool shared = std::any_of(defs.cbegin() + ancestor.defsBegin, defs.cbegin() + ancestor.defsEnd, [&](const Def &other) {
                    return other.depth == 0 && other.keyword == u"func"_s && other.name == def.name;
                });
                if (shared) {
                    const QString baseName = className.match(ancestor.text).captured(1);
                    def.reachedBy = u"overrides "_s + (baseName.isEmpty() ? QFileInfo(ancestor.rel).completeBaseName() : baseName) + u"'s, called through it"_s;
                    break;
                }
            }
        }
    };
    for (qsizetype f = 0; f < files.size(); ++f) {
        const FileEntry &file = files.at(f);
        if (!file.rel.endsWith(u".gd"_s)) {
            continue;
        }
        mark(file.defsBegin, file.defsEnd, 0, chain(base(int(f)), int(f)));
        // An inner class that extends a project script: GDScript calls every
        // method virtually, so the base's own calls reach the inner class's
        // versions (a probe's `class Counted extends Builder:` counting
        // Builder's `_overlaps()`).
        QStringList lines;
        for (int c = file.defsBegin; c < file.defsEnd; ++c) {
            const Def &inner = defs.at(c);
            if (inner.keyword != u"class"_s) {
                continue;
            }
            if (lines.isEmpty()) {
                lines = file.text.split(u'\n');
            }
            if (inner.line < 1 || inner.line > lines.size()) {
                continue;
            }
            const QList<int> ancestors = chain(named(innerExtends.match(lines.at(inner.line - 1))), int(f));
            int end = c + 1;
            while (end < file.defsEnd && defs.at(end).depth > inner.depth) {
                ++end;
            }
            mark(c + 1, end, inner.depth + 1, ancestors);
        }
    }
}
} // namespace

CodeMap::Data CodeMap::Data::fromFiles(QList<FileEntry> files, const QStringList &skipped)
{
    // 0. JavaScript's and Python's imports: which file each one names, then
    //    what each file can use through them.
    QHash<QString, int> byPath;
    for (qsizetype i = 0; i < files.size(); ++i) {
        byPath.insert(files.at(i).rel, int(i));
    }
    for (FileEntry &file : files) {
        if (!file.module) {
            continue;
        }
        const bool python = file.rel.endsWith(u".py"_s);
        for (Imports::Import &import : file.module->imports) {
            import.target = python ? Imports::resolvePython(file.rel, import.source, byPath) : Imports::resolve(file.rel, import.source, byPath);
        }
    }
    // The files C, C++, QML and Godot's files name, for blast_radius.
    const QHash<QString, QStringList> fileNames = Imports::fileNames(byPath);
    for (FileEntry &file : files) {
        const QString ext = extensionOf(file.rel);
        const bool qml = ext == u"qml"_s;
        const bool godot = ext == u"gd"_s || ext == u"tscn"_s || ext == u"tres"_s || ext == u"godot"_s;
        const bool buildList = isBuildList(file.rel);
        for (Imports::Import &import : file.named) {
            import.target = qml         ? Imports::resolveQmlImport(file.rel, import.source, byPath)
                            : godot     ? Imports::resolveGodotPath(file.rel, import.source, byPath)
                            : buildList ? Imports::resolveBeside(file.rel, import.source, byPath)
                                        : Imports::resolveInclude(file.rel, import.source, byPath, fileNames);
        }
    }
    QList<Sight> sights;
    for (qsizetype f = 0; f < files.size(); ++f) {
        sights.append(sightOf(files, int(f)));
    }
    for (qsizetype f = 0; f < files.size(); ++f) {
        files[f].sight = sights.at(f);
    }
    // 1. Every definition, from the outline's scanner.
    QList<Def> defs;
    for (qsizetype index = 0; index < files.size(); ++index) {
        FileEntry &file = files[index];
        file.defsBegin = int(defs.size());
        if (!file.comment.isEmpty()) {
            findDefinitions(int(index), file, defs);
        }
        file.defsEnd = int(defs.size());
    }
    // A JavaScript file QML imports (`import "utils.js" as Utils`) is reached
    // through that name: `Utils.splitMarkdown(…)`. Not in Kognit.
    static const QRegularExpression scriptImport(uR"re(^\s*\.?import\s+"([^"]+\.m?js)"\s+as\s+(\w+))re"_s,
                                                 QRegularExpression::MultilineOption);
    for (const FileEntry &file : std::as_const(files)) {
        if (!file.rel.endsWith(u".qml"_s) && !file.rel.endsWith(u".js"_s)) {
            continue;
        }
        const QString folder = QFileInfo(file.rel).path();
        for (auto match = scriptImport.globalMatch(file.text); match.hasNext();) {
            const QRegularExpressionMatch found = match.next();
            const QString path = QDir::cleanPath(folder == u"."_s ? found.captured(1) : folder + u'/' + found.captured(1));
            const auto target = byPath.constFind(path);
            if (target == byPath.cend()) {
                continue;
            }
            const FileEntry &script = files.at(*target);
            for (int d = script.defsBegin; d < script.defsEnd; ++d) {
                Def &def = defs[d];
                if (def.depth == 0 && def.isFunction() && !def.owners.contains(found.captured(2))) {
                    def.owners.append(found.captured(2));
                    def.form = Form::AnyCall;
                }
            }
        }
    }
    markGdscriptOverrides(files, byPath, defs);
    std::map<QString, QList<int>> byName;
    for (qsizetype i = 0; i < defs.size(); ++i) {
        byName[defs.at(i).name].append(int(i));
    }
    // 2. Where each defined name appears. Only defined names (the names of
    //    the types that own methods, and the names imports give things:
    //    `load as fetchAll`) are counted, so the tables stay small.
    QSet<QString> names;
    for (const auto &[name, ids] : byName) {
        names.insert(name);
    }
    for (const Def &def : std::as_const(defs)) {
        for (const QString &owner : def.owners) {
            names.insert(owner);
        }
        for (const QString &alias : def.aliases) {
            names.insert(alias);
        }
    }
    for (const FileEntry &file : std::as_const(files)) {
        if (file.module) {
            for (const Imports::Import &import : file.module->imports) {
                for (const auto &[theirs, ours] : import.names) {
                    names.insert(ours);
                }
            }
        }
    }
    for (FileEntry &file : files) {
        file.types = declaredTypes(file, defs.mid(file.defsBegin, file.defsEnd - file.defsBegin), byName);
        if (!isBuildList(file.rel)) {
            file.words = countWords(file, names, defs.mid(file.defsBegin, file.defsEnd - file.defsBegin), file.qualified);
        }
    }
    Data data;
    data.files = std::move(files);
    data.defs = std::move(defs);
    data.byName = std::move(byName);
    data.skipped = skipped;
    data.byPath = std::move(byPath);
    data.markWhatEntryPointsExport();
    return data;
}

// A module no file here imports is an entry point: a page, a configuration
// file, a library's front door. What it exports is for whoever loads it (a
// framework, another project), so those are not suspects; nor is what it
// only hands on from other files.
void CodeMap::Data::markWhatEntryPointsExport()
{
    QList<bool> imported(files.size(), false);
    for (qsizetype f = 0; f < files.size(); ++f) {
        if (const auto &module = files.at(f).module) {
            for (const Imports::Import &import : module->imports) {
                if (import.target && *import.target != f) {
                    imported[*import.target] = true;
                }
            }
        }
    }
    // What the entry points offer: (file, name there) of each thing,
    // followed to where it is really defined, since an entry point often
    // only hands on what other files define.
    QSet<std::pair<int, QString>> offered;
    QSet<int> seen;
    QList<int> todo;
    for (qsizetype f = 0; f < files.size(); ++f) {
        if (files.at(f).asModule() && !imported.at(f)) {
            todo.append(int(f));
        }
    }
    // `export * from` adds a whole file's exports to the entry point's.
    while (!todo.isEmpty()) {
        const int f = todo.takeLast();
        if (seen.contains(f)) {
            continue;
        }
        seen.insert(f);
        const auto &module = files.at(f).module;
        if (!module) {
            continue;
        }
        QStringList names;
        for (const auto &[exported, local] : module->exports) {
            names.append(exported);
        }
        for (const Imports::Import &import : module->imports) {
            if (import.reexport) {
                for (const auto &[theirs, ours] : import.names) {
                    names.append(ours);
                }
            }
        }
        for (const QString &name : std::as_const(names)) {
            if (const auto home = origin(files, f, name, 0)) {
                offered.insert(*home);
            }
        }
        for (const Imports::Import &import : module->imports) {
            if (import.reexport && import.whole && import.target) {
                todo.append(*import.target);
            }
        }
    }
    for (Def &def : defs) {
        if (!def.reachedBy.isEmpty() || !def.inModule || !offered.contains({def.file, def.name})) {
            continue;
        }
        def.reachedBy = imported.at(def.file) ? u"exported through an entry point"_s : u"exported from a file nothing here imports: an entry point"_s;
    }
}

// How file `user` can reach `def`: see Reach.
Reach CodeMap::Data::reach(const Def &def, int user) const
{
    const FileEntry &file = files.at(user);
    if (!def.inModule || user == def.file || !file.importsRule()) {
        return {Reach::Unruled, {}};
    }
    const auto named = file.sight.named.constFind(def.file);
    if (named != file.sight.named.cend()) {
        const auto local = named->constFind(def.name);
        if (local != named->cend()) {
            return {Reach::Named, *local};
        }
    }
    const auto &home = files.at(def.file).module;
    if (!home) {
        return {Reach::Unruled, {}};
    }
    const QStringList exportedAs = home->exportedAs(def.name);
    if (file.sight.whole.contains(def.file) && (!exportedAs.isEmpty() || home->defaultIsUnnamed())) {
        return {Reach::Whole, {}};
    }
    // An import the map could not follow to a file, of a name this thing is
    // exported under: it may be this.
    for (const QString &exported : exportedAs) {
        const auto loose = file.sight.loose.constFind(exported);
        if (loose != file.sight.loose.cend()) {
            return {Reach::Named, *loose};
        }
    }
    return {Reach::No, {}};
}

// Whether a name in file `user` may be taken as a tie to file `home`.
// Between two JavaScript files where `home` is a module it may only if
// `user` imports from it: a method there is otherwise matched by its name
// alone (`.get(…)`), which says too little to tie two files.
bool CodeMap::Data::mayTie(int home, int user) const
{
    const Sight &sight = files.at(user).sight;
    return home == user || !files.at(home).asModule() || !files.at(user).importsRule() || sight.named.contains(home) || sight.whole.contains(home);
}

// Whether `def` is a function inside something with no name (another
// function, an object written in place) in a JavaScript module that file
// `user` imports nothing from. Such a function is matched by its bare name,
// `.push(…)`, and a file with no tie to its module is almost surely calling
// something else of that name.
bool CodeMap::Data::outOfSight(const Def &def, int user) const
{
    return def.depth > 0 && def.owners.isEmpty() && def.form == Form::AnyCall && !mayTie(def.file, user);
}

// Whether file `user` can see `def` at all: in a language that works with
// its own, and not one of another file's QML ids. Not in Kognit.
bool CodeMap::Data::sees(int user, const Def &def) const
{
    if (user == def.file) {
        return true;
    }
    return !def.fileLocal && languageFriends(files.at(def.file).language, files.at(user).language);
}

// How a use of `def` is written in file `file`: the name to look for and its
// form. None when the file cannot reach it.
std::optional<std::pair<QString, Form>> CodeMap::Data::writtenAs(const Def &def, int file) const
{
    if (!sees(file, def)) {
        return std::nullopt;
    }
    const Reach reached = reach(def, file);
    switch (reached.kind) {
    case Reach::Unruled:
        // Python's `import app.views` (or `from app import views`) and then
        // `views.show()`: with the whole file imported, a use after a `.`
        // counts, as it does for a JavaScript module.
        if (def.depth == 0 && file != def.file && files.at(file).sight.whole.contains(def.file)) {
            return std::make_pair(def.name, throughAName(def.form));
        }
        return std::make_pair(def.name, def.form);
    case Reach::No:
        return std::nullopt;
    case Reach::Named:
        return std::make_pair(reached.local, def.form);
    case Reach::Whole:
        return std::make_pair(def.name, throughAName(def.form));
    }
    return std::nullopt;
}

// How often `def` is used in file `file`: appearances of its name written
// the way a use of it is (see Form), not counting the definitions of that
// name in the file themselves.
quint32 CodeMap::Data::usesIn(const Def &def, int file) const
{
    const QHash<QString, Count> &words = files.at(file).words;
    // A method is only looked for where its type is named.
    if (!def.owners.isEmpty() && file != def.file
        && std::none_of(def.owners.cbegin(), def.owners.cend(), [&](const QString &owner) {
               return words.contains(owner);
           })) {
        return 0;
    }
    if (outOfSight(def, file)) {
        return 0;
    }
    // Between JavaScript modules, only where it is imported, and under the
    // name the import gives it.
    const auto written = writtenAs(def, file);
    if (!written) {
        return 0;
    }
    return counted(def, file, written->first, written->second) + aliasUses(def, file);
}

// Whether a use written after the type's name `qualifier` (`Base64.decode(…)`)
// is another type's: the name isn't one of `def`'s owners, and either
// nothing here is called that (it is the language's or a library's type) or
// it owns another definition of this name. Not in Kognit.
bool CodeMap::Data::foreign(const Def &def, QStringView qualifier) const
{
    if (qualifier.isEmpty() || def.owners.isEmpty() || qualifier == u"Self" || qualifier == u"Companion") {
        return false;
    }
    // On what `Toast.makeText(…)` gave back: a library's object, unless the
    // definition extends a library's type (`fun JsonElement.pretty()`),
    // which is called on just such objects.
    const bool chained = qualifier.endsWith(u')');
    if (chained && byName.find(def.owners.first()) == byName.cend()) {
        return false;
    }
    const QString name = (chained ? qualifier.chopped(1) : qualifier).toString();
    if (def.owners.contains(name)) {
        return false;
    }
    if (byName.find(name) == byName.cend()) {
        return true;
    }
    const QList<int> &same = byName.at(def.name);
    return std::any_of(same.cbegin(), same.cend(), [&](int other) {
        return defs.at(other).owners.contains(name);
    });
}

// How often `word` in file `file` is written the way a use of `def` is (in
// the form `form`; with `naming`, every way that could name it), less the
// appearances after another type's name.
quint32 CodeMap::Data::counted(const Def &def, int file, const QString &word, Form form, bool naming) const
{
    const FileEntry &entry = files.at(file);
    const auto count = entry.words.constFind(word);
    if (count == entry.words.cend()) {
        return 0;
    }
    // C++ reads a Q_PROPERTY through its READ function, and writes its name
    // only in a string (`property("replaying")`); elsewhere the word is a
    // parameter or a variable (`setReplaying(bool replaying)`). Not in Kognit.
    if (cppProperty(def) && entry.language == u"c"_s) {
        return count->named;
    }
    quint32 total = naming ? count->naming(form) : count->of(form);
    const auto qualified = entry.qualified.constFind(word);
    // The plain calls written with a type's name in front, `Foo::load()`.
    quint32 qualifiedPlainCalls = 0;
    if (qualified != entry.qualified.cend() && !def.owners.isEmpty()) {
        for (auto it = qualified->cbegin(); it != qualified->cend(); ++it) {
            qualifiedPlainCalls += it->plainCalls;
            if (foreign(def, it.key())) {
                total -= naming ? it->naming(form) : it->of(form);
            }
        }
    }
    // `reload()` inside `object Apps`, which has a `reload` of its own, is
    // that one.
    if ((form == Form::AnyCall || form == Form::PlainCall) && definesOwn(def, file, word)) {
        total -= std::min(total, count->plainCalls - qualifiedPlainCalls);
    }
    return total;
}

// The lines of file `file` that define something called `name`.
QSet<int> CodeMap::Data::definingLines(int file, const QString &name) const
{
    QSet<int> lines;
    for (int d = files.at(file).defsBegin; d < files.at(file).defsEnd; ++d) {
        if (defs.at(d).name == name) {
            lines.insert(defs.at(d).line);
        }
    }
    return lines;
}

// Whether file `file` (not `def`'s own) defines a method of the same name
// for another type: its calls written plainly, `reload()`, are then its
// own. Not in Kognit.
bool CodeMap::Data::definesOwn(const Def &def, int file, const QString &word) const
{
    if (def.owners.isEmpty() || file == def.file) {
        return false;
    }
    const FileEntry &entry = files.at(file);
    for (int d = entry.defsBegin; d < entry.defsEnd; ++d) {
        const Def &other = defs.at(d);
        if (other.name == word && !other.owners.isEmpty() && !def.owners.contains(other.owners.first())) {
            return true;
        }
    }
    return false;
}

// The uses of `def`'s aliases (a QML signal's handlers) in file `file`.
quint32 CodeMap::Data::aliasUses(const Def &def, int file) const
{
    quint32 total = 0;
    for (const QString &alias : def.aliases) {
        const auto count = files.at(file).words.constFind(alias);
        total += count == files.at(file).words.cend() ? 0 : count->mentions;
        // `function onReported()` in a `Connections`: a handler, written as
        // a definition, whose own name countWords passes over. (Only a
        // handler's: a GDScript script's file name is an alias too, and a
        // `var party` is no use of the class Party.) Not in Kognit.
        const bool handler = alias.size() > 2 && alias.startsWith(u"on"_s) && alias.at(2).isUpper();
        if (const auto handlers = handler ? byName.find(alias) : byName.cend(); handlers != byName.cend()) {
            for (const int id : handlers->second) {
                total += defs.at(id).file == file ? 1 : 0;
            }
        }
    }
    return total;
}

// How often `def` is used, in all the files together.
quint32 CodeMap::Data::usesOf(const Def &def) const
{
    quint32 total = 0;
    for (qsizetype f = 0; f < files.size(); ++f) {
        total += usesIn(def, int(f));
    }
    return total;
}

// How often `def`'s name is written anywhere it could mean `def`: called, or
// passed along by name. (A name on its own definition line is never
// counted: see countWords.)
quint32 CodeMap::Data::namedElsewhere(const Def &def) const
{
    quint32 total = 0;
    for (qsizetype f = 0; f < files.size(); ++f) {
        if (const auto written = writtenAs(def, int(f))) {
            total += counted(def, int(f), written->first, written->second, true) + aliasUses(def, int(f));
            // Declared, or named in a test: no use, but meant.
            const auto count = files.at(f).words.constFind(written->first);
            total += count == files.at(f).words.cend() ? 0 : count->aside;
        }
    }
    return total;
}

// How often a function's name is written with no call: handed over by name
// (`addEventListener('click', save)`), or named in text.
quint32 CodeMap::Data::passedByName(const Def &def) const
{
    quint32 total = 0;
    for (qsizetype f = 0; f < files.size(); ++f) {
        if (const auto written = writtenAs(def, int(f))) {
            const quint32 naming = counted(def, int(f), written->first, written->second, true);
            const quint32 uses = counted(def, int(f), written->first, written->second);
            total += naming > uses ? naming - uses : 0;
        }
    }
    return total;
}

// The files nothing here imports, in path order: entry points (a page, a
// script a command runs, a configuration file) or dead files. Only among
// files whose imports are read (JavaScript and TypeScript modules,
// components, Python), and for each of those languages only once some file
// in it is imported: a project of loose scripts has no such ties to miss.
// Tests, __init__.py and __main__.py, type declarations (.d.ts) and
// third-party code are left out.
QList<int> CodeMap::Data::notImported() const
{
    // Two families: a JavaScript file may import a component and the other
    // way round; Python stands alone.
    const auto python = [&](qsizetype f) {
        return files.at(f).rel.endsWith(u".py"_s) ? 1 : 0;
    };
    QList<bool> imported(files.size(), false);
    bool familyTied[2] = {false, false}; // JavaScript's, Python's
    for (qsizetype f = 0; f < files.size(); ++f) {
        if (const auto &module = files.at(f).module) {
            for (const Imports::Import &import : module->imports) {
                if (import.target && *import.target != f) {
                    imported[*import.target] = true;
                    familyTied[python(*import.target)] = true;
                }
            }
        }
    }
    QList<int> lone;
    for (qsizetype f = 0; f < files.size(); ++f) {
        const FileEntry &file = files.at(f);
        if (imported.at(f) || !familyTied[python(f)]) {
            continue;
        }
        // An old-style script (no import, no export) is loaded by a page,
        // not imported.
        const bool counted = file.asModule() || !isScript(file.rel);
        // A Python script run by itself says so: a `#!` line, or a
        // `__main__` guard. And a script the project's Markdown names
        // (`python3 tools/fonts.py`) is run by hand. Not in Kognit.
        static const QRegularExpression mainGuard(uR"re(__name__\s*==\s*['"]__main__['"])re"_s);
        const bool runByItself = (python(f) && (file.text.startsWith(u"#!"_s) || mainGuard.match(file.text).hasMatch()))
            || namedInDocs.contains(QFileInfo(file.rel).fileName());
        if (counted && !runByItself && file.module && !file.thirdParty && !isLeftOut(file.rel)) {
            lone.append(int(f));
        }
    }
    return lone;
}

// The definitions nothing else mentions and nothing else is known to reach,
// in file and line order.
QList<int> CodeMap::Data::suspects() const
{
    QList<int> found;
    for (qsizetype d = 0; d < defs.size(); ++d) {
        const Def &def = defs.at(d);
        if (!def.reachedBy.isEmpty() || namedElsewhere(def) > 0) {
            continue;
        }
        // A class written in several parts (`Partial Class`), one of them
        // generated or otherwise reached, is one class.
        if (def.form == Form::Mention) {
            const QList<int> &same = byName.at(def.name);
            if (std::any_of(same.cbegin(), same.cend(), [&](int other) {
                    return !defs.at(other).reachedBy.isEmpty();
                })) {
                continue;
            }
        }
        found.append(int(d));
    }
    return found;
}

// A warning for the answers when files were left out: what those files use
// was not counted. Empty when everything was read.
QString CodeMap::Data::skippedNote() const
{
    if (skipped.isEmpty()) {
        return {};
    }
    const QStringList names = skipped.mid(0, 6);
    const QString more = skipped.size() > names.size() ? u" and "_s + QString::number(skipped.size() - names.size()) + u" more"_s : QString();
    return u"Not read (too large): "_s + names.join(u", "_s) + more
        + u". Uses inside them are not counted, so something used only there looks unused.\n"_s;
}

// The overview: how much was read, the most used names, how many suspects.
QString CodeMap::Data::summary() const
{
    int codeFiles = 0;
    int othersFiles = 0;
    int othersDefs = 0;
    for (const FileEntry &file : files) {
        codeFiles += file.comment.isEmpty() ? 0 : 1;
        if (file.thirdParty) {
            ++othersFiles;
            othersDefs += file.defsEnd - file.defsBegin;
        }
    }
    QString out = u"Code map: "_s + QString::number(defs.size() - othersDefs) + u" definitions in "_s + QString::number(codeFiles - othersFiles)
        + u" code files"_s;
    if (othersFiles > 0) {
        QStringList folders;
        for (const QString &folder : ThirdPartyFolders) {
            if (std::any_of(files.cbegin(), files.cend(), [&](const FileEntry &f) {
                    return inFolder(f.rel, folder);
                })) {
                folders.append(folder + u'/');
            }
        }
        out += u", and "_s + QString::number(othersDefs) + u" more in "_s + plural(othersFiles, u"file"_s) + u" of third-party code ("_s
            + folders.join(u", "_s) + u"), which are mapped but not ranked or suspected"_s;
    }
    out += u".\n"_s + skippedNote();
    // Names with one definition only: the others cannot be ranked.
    QList<std::pair<quint32, int>> used;
    for (const auto &[name, ids] : byName) {
        // A QML id is busy in its own file only: not news in an overview. Nor
        // is a name of a letter or two (`y`), which is everywhere.
        if (ids.size() != 1 || files.at(defs.at(ids.first()).file).thirdParty || defs.at(ids.first()).fileLocal || name.size() < 3) {
            continue;
        }
        // Nor one the language's own types have (`size`): its count is
        // mostly theirs.
        if (defs.at(ids.first()).isFunction() && !Builtins::sharedWith(files.at(defs.at(ids.first()).file).rel, name).isEmpty()) {
            continue;
        }
        const quint32 uses = usesOf(defs.at(ids.first()));
        if (uses > 0) {
            used.append({uses, ids.first()});
        }
    }
    std::stable_sort(used.begin(), used.end(), [&](const auto &a, const auto &b) {
        return a.first != b.first ? a.first > b.first : defs.at(a.second).name < defs.at(b.second).name;
    });
    if (!used.isEmpty()) {
        out += u"\nMost used:\n"_s;
        for (qsizetype i = 0; i < used.size() && i < 15; ++i) {
            const Def &d = defs.at(used.at(i).second);
            out += u"- "_s + d.keyword + u' ' + d.name + u" ("_s + files.at(d.file).rel + u':' + QString::number(d.line) + u"): "_s
                + plural(used.at(i).first, u"use"_s) + u'\n';
        }
    }
    out += u"\nPossibly unused: "_s + QString::number(suspects().size())
        + u" (ask with unused: true).\nAsk with name: \"<a function or type>\" for its users, or file: \"<path>\" for what a file defines and leans on.\n"_s
        + Caveat;
    return out;
}

// The definitions `asked` names: `load`, or `Tree::new` (`Tree.new`) for the
// `new` that belongs to `Tree` only. When there is none, `error` says what
// was found instead.
namespace
{
// The owner a name is asked with, if any, and the name: `Tree` and `new`
// for `a::b::Tree::new` (the owner is the last part), or `Tree.new`.
std::pair<std::optional<QString>, QString> ownerAndName(const QString &askedText)
{
    const QString asked = askedText.trimmed();
    qsizetype cut = asked.lastIndexOf(u"::"_s);
    qsizetype cutLength = 2;
    if (cut < 0) {
        cut = asked.lastIndexOf(u'.');
        cutLength = 1;
    }
    if (cut > 0 && cut + cutLength < asked.size()) {
        const QString before = asked.left(cut);
        return {before.mid(std::max(before.lastIndexOf(u'.'), before.lastIndexOf(u':')) + 1), asked.mid(cut + cutLength)};
    }
    return {std::nullopt, asked};
}
}

std::optional<QList<int>> CodeMap::Data::definitionsNamed(const QString &askedText, QString *error) const
{
    const auto [owner, name] = ownerAndName(askedText);
    const auto all = byName.find(name);
    if (all == byName.cend()) {
        // Not a definition the map found: near misses help a typo.
        QStringList near;
        for (const auto &[key, ids] : byName) {
            if (key.toLower().contains(name.toLower())) {
                near.append(key);
                if (near.size() == 12) {
                    break;
                }
            }
        }
        *error = near.isEmpty() ? QString(u"No definition named `"_s + name + u"` was found in the project's code."_s)
                                : QString(u"No definition named `"_s + name + u"`. Names containing it: "_s + near.join(u", "_s) + u'.');
        return std::nullopt;
    }
    QList<int> ids;
    if (owner) {
        for (const int d : all->second) {
            if (defs.at(d).owners.contains(*owner)) {
                ids.append(d);
            }
        }
    } else {
        ids = all->second;
    }
    if (ids.isEmpty()) {
        // The owners there are, to ask again with.
        QStringList owners;
        for (const int d : all->second) {
            if (!defs.at(d).owners.isEmpty()) {
                owners.append(defs.at(d).owners.first());
            }
        }
        owners.sort();
        owners.removeDuplicates();
        *error = u"No `"_s + name + u"` belongs to `"_s + owner.value_or(QString()) + u"`. `"_s + name + u"` is defined "_s
            + plural(all->second.size(), u"time"_s) + u", belonging to: "_s + (owners.isEmpty() ? u"nothing (it stands alone)"_s : owners.join(u", "_s))
            + u'.';
        return std::nullopt;
    }
    return ids;
}

// The report for the definitions `ids` (at least one, all of one name):
// where it is defined, who uses it (by file and by the function the use is
// in) and, for a function, what it calls in turn.
NameReport CodeMap::Data::reportOf(const QList<int> &ids) const
{
    NameReport report;
    for (qsizetype f = 0; f < files.size(); ++f) {
        const FileEntry &file = files.at(f);
        // When several definitions share the name, a use in this file may be
        // of any of them: take the one that sees the most here (each looks
        // only where its own type is named). On a tie the last, as Rust's
        // max_by_key gives.
        quint32 uses = 0;
        int best = -1;
        for (const int d : ids) {
            const quint32 here = usesIn(defs.at(d), int(f));
            if (best < 0 || here >= uses) {
                uses = here;
                best = d;
            }
        }
        bool maybe = false;
        if (uses == 0) {
            // A method's calls in a file that doesn't name its type.
            for (const int d : ids) {
                const Def &def = defs.at(d);
                // (A file with a method of this name of its own, for another
                // type, calls that one.)
                if (def.owners.isEmpty() || def.file == int(f) || outOfSight(def, int(f)) || definesOwn(def, int(f), def.name)) {
                    continue;
                }
                const auto written = writtenAs(def, int(f));
                const quint32 here = (written ? counted(def, int(f), written->first, written->second) : 0) + aliasUses(def, int(f));
                if (here > uses) {
                    uses = here;
                    best = d;
                }
            }
            if (uses == 0) {
                continue;
            }
            maybe = true;
        }
        // What to look for here: a JavaScript import may give it another
        // name.
        const auto written = writtenAs(defs.at(best), int(f));
        if (!written) {
            continue;
        }
        const QList<QStringView> textLines = linesOf(file.text);
        const Form form = written->second;
        // The lines, grouped by the function each is in, so the reader sees
        // who calls it and can open the right place at once.
        QList<Place> places;
        int kept = 0;
        const QStringList &aliases = defs.at(best).aliases;
        const bool ownHere = definesOwn(defs.at(best), int(f), written->first);
        const bool onlyNamed = cppProperty(defs.at(best)) && file.language == u"c"_s;
        for (const int line : linesWith(
                 file,
                 written->first,
                 [&](bool dotted, Follow follow, QStringView qualifier) {
                     return formMatches(form, dotted, follow) && !foreign(defs.at(best), qualifier)
                         && !(ownHere && !dotted && follow == Follow::Call && qualifier.isEmpty()) && (!onlyNamed || follow == Follow::Named);
                 },
                 aliases, definingLines(int(f), written->first))) {
            if (kept++ == MaxLinesKept) {
                break;
            }
            const int inside = functionAt(int(f), textLines, line);
            if (!places.isEmpty() && places.last().inside == inside) {
                places.last().lines.append(line);
            } else {
                places.append(Place{inside, {line}});
            }
        }
        (maybe ? report.maybe : report.users).append({int(f), uses, places});
    }
    // Most uses first; then by path, so the order never shifts.
    for (QList<FileUses> *list : {&report.users, &report.maybe}) {
        std::stable_sort(list->begin(), list->end(), [&](const FileUses &a, const FileUses &b) {
            return a.uses != b.uses ? a.uses > b.uses : files.at(a.file).rel < files.at(b.file).rel;
        });
    }
    // A function handed over by name (`addEventListener('click', save)`) is
    // used without ever being called in the text.
    if (report.users.isEmpty()) {
        report.named = namedWithoutACall(ids);
    }
    // The other direction, for one function: what it calls.
    // (A C++ signal has no body: moc writes it.)
    if (ids.size() == 1 && defs.at(ids.first()).isFunction() && defs.at(ids.first()).keyword != u"signal"_s) {
        report.calls = callsOf(defs.at(ids.first()));
    }
    report.defs = ids;
    // Definitions of the same name that were not asked about.
    report.sharing = int(byName.at(defs.at(ids.first()).name).size() - ids.size());
    return report;
}

// reportOf written out, for the agent's tool.
QString CodeMap::Data::aboutName(const QString &asked, const QString &notFound) const
{
    QString error;
    const std::optional<QList<int>> ids = definitionsNamed(asked, &error);
    if (!ids) {
        return notFound.isEmpty() ? error : QString(error + u' ' + notFound);
    }
    const NameReport report = reportOf(*ids);
    QString out = definedAt(report.defs, true);
    // What extends it, or overrides it, by name. Not in Kognit.
    out += extendersText(report.defs);
    const Def &first = defs.at(report.defs.first());
    // A function's uses are calls; a C++ signal's are emits and handlers.
    const bool called = first.isFunction() && first.keyword != u"signal"_s;
    // `items.size()` is the Array's far more often than the project's own
    // `size`. Not in Kognit.
    if (const QString builtins = first.isFunction() ? Builtins::sharedWith(files.at(first.file).rel, first.name) : QString(); !builtins.isEmpty()) {
        out += u"Its name is also a method of the language's own types ("_s + builtins
            + u"): many of the calls below may be of those, mostly the ones after a `.`.\n"_s;
    }
    if (report.defs.size() > 1) {
        out += QString::number(report.defs.size()) + u" definitions share this name: the uses below are of any of them. Ask for `Owner::"_s + first.name
            + u"` to look at one.\n"_s;
    } else if (const qsizetype all = qsizetype(byName.at(first.name).size()); all > 1) {
        // Asked for as `StartScreen.open`: the other 21 `open`s are left out
        // only where a value's type is written. Not in Kognit.
        out += u"One of "_s + QString::number(all) + u" definitions named "_s + first.name + u": a call below on a value whose type isn't written may be another type's.\n"_s;
    }
    const auto joinLines = [](const QList<int> &lines, qsizetype most) {
        QStringList shown;
        for (qsizetype i = 0; i < lines.size() && i < most; ++i) {
            shown.append(QString::number(lines.at(i)));
        }
        return shown.join(u", "_s);
    };
    // One file's uses, grouped by the function each is in.
    const auto userLine = [&](const FileUses &user) {
        // The first dozen lines of the file, in their groups. (The report
        // holds more.)
        qsizetype left = MaxLinesShown;
        QStringList places;
        QList<QStringView> text;
        for (const Place &place : user.places) {
            if (left == 0) {
                break;
            }
            const qsizetype taken = std::min(left, place.lines.size());
            left -= taken;
            if (place.inside >= 0) {
                places.append(u"in "_s + defs.at(place.inside).name + u": "_s + joinLines(place.lines, taken));
                continue;
            }
            // Outside any function, an `import` line is told apart: it
            // brings the name in, rather than using it.
            if (text.isEmpty()) {
                text = linesOf(files.at(user.file).text);
            }
            QList<int> imports;
            QList<int> others;
            for (qsizetype i = 0; i < taken; ++i) {
                const int line = place.lines.at(i);
                const QStringView code = line - 1 < text.size() ? trimStart(text.at(line - 1)) : QStringView();
                const bool importing = code.startsWith(u"import ") || code.startsWith(u"from ") || code.startsWith(u"using ") || code.startsWith(u"#include");
                (importing ? imports : others).append(line);
            }
            if (!imports.isEmpty()) {
                places.append(u"in the imports: "_s + joinLines(imports, imports.size()));
            }
            if (!others.isEmpty()) {
                places.append(u"outside any function: "_s + joinLines(others, others.size()));
            }
        }
        return u"- "_s + files.at(user.file).rel + u": "_s + QString::number(user.uses) + u" ("_s + places.join(u"; "_s) + u")\n"_s;
    };
    QString maybePart;
    if (!report.maybe.isEmpty()) {
        QStringList types;
        quint32 total = 0;
        for (const int id : report.defs) {
            if (!defs.at(id).owners.isEmpty() && !types.contains(defs.at(id).owners.first())) {
                types.append(defs.at(id).owners.first());
            }
        }
        for (const FileUses &user : report.maybe) {
            total += user.uses;
        }
        const QString word = called ? u"call"_s : u"use"_s;
        maybePart = (report.users.isEmpty() ? u"Maybe "_s : u"Maybe also "_s) + plural(total, word) + u" in "_s + plural(report.maybe.size(), u"file"_s)
            + (report.maybe.size() == 1 ? u" that never names "_s : u" that never name "_s) + types.join(u" or "_s)
            + u" (the type may be inferred, as in Kotlin or with `auto`, or these are another type's "_s + first.name + u"):\n"_s;
        constexpr qsizetype MaxMaybe = 10;
        for (qsizetype u = 0; u < report.maybe.size() && u < MaxMaybe; ++u) {
            maybePart += userLine(report.maybe.at(u));
        }
        if (report.maybe.size() > MaxMaybe) {
            maybePart += u"(and "_s + QString::number(report.maybe.size() - MaxMaybe) + u" more files)\n"_s;
        }
    }
    if (report.users.isEmpty() && !report.maybe.isEmpty()) {
        out += u"Not "_s + (called ? u"called"_s : u"used"_s) + u" in any file that names its type.\n"_s + maybePart;
    } else if (report.users.isEmpty()) {
        out += u"Not "_s + (called ? u"called"_s : u"used"_s) + u" anywhere in the files read.\n"_s;
        if (!report.named.isEmpty()) {
            out += u"Its name is written without a call (passed as a value, or in text):\n"_s;
            for (qsizetype i = 0; i < report.named.size() && i < 10; ++i) {
                out += u"- "_s + files.at(report.named.at(i).first).rel + u": "_s + joinLines(report.named.at(i).second, MaxLinesShown) + u'\n';
            }
            if (report.named.size() > 10) {
                out += u"(and "_s + QString::number(report.named.size() - 10) + u" more files)\n"_s;
            }
        }
    } else {
        out += plural(report.totalUses(), called ? u"call"_s : u"use"_s) + u" in "_s + plural(report.users.size(), u"file"_s) + u":\n"_s;
        for (qsizetype u = 0; u < report.users.size() && u < 40; ++u) {
            out += userLine(report.users.at(u));
        }
        if (report.users.size() > 40) {
            out += u"(and "_s + QString::number(report.users.size() - 40) + u" more files)\n"_s;
        }
        out += maybePart;
    }
    if (report.calls) {
        const QList<Callee> &calls = *report.calls;
        if (calls.isEmpty()) {
            out += u"It calls none of the project's own functions.\n"_s;
        } else {
            out += u"It calls "_s + plural(calls.size(), u"function"_s) + u" of the project's own:\n"_s;
            constexpr qsizetype Max = 30;
            for (qsizetype i = 0; i < calls.size() && i < Max; ++i) {
                const Callee &callee = calls.at(i);
                QString place;
                if (callee.defs.size() == 1) {
                    const Def &d = defs.at(callee.defs.first());
                    place = files.at(d.file).rel + u':' + QString::number(d.line);
                } else {
                    place = u"one of "_s + QString::number(callee.defs.size()) + u" definitions"_s;
                }
                out += u"- "_s + callee.name + u" ("_s + place + u"): "_s + QString::number(callee.count) + u'\n';
            }
            if (calls.size() > Max) {
                out += u"(and "_s + QString::number(calls.size() - Max) + u" more)\n"_s;
            }
        }
    }
    out += Caveat;
    return out;
}

namespace
{

// A name's answer gives each definition's first line only when it has at
// most this many; one defined in more places is asked again as
// `Owner::name`. Each line is cut at MaxFirstLine characters, and a
// signature whose brackets stay open goes on over at most MaxFirstLineRows
// lines.
constexpr int MaxFirstLines = 5;
constexpr int MaxFirstLine = 120;
constexpr int MaxFirstLineRows = 8;

// Words that, beside a definition's keyword and name, say nothing the line
// above it doesn't: `pub struct Dialog {` is no more than "struct Dialog".
bool saysNothing(QStringView word)
{
    static const QSet<QString> words{u"pub"_s,       u"crate"_s,     u"export"_s,   u"default"_s, u"public"_s, u"private"_s,
                                     u"protected"_s, u"internal"_s,  u"static"_s,   u"async"_s,   u"inline"_s, u"override"_s,
                                     u"final"_s,     u"abstract"_s,  u"virtual"_s,  u"open"_s,    u"sealed"_s};
    return words.contains(word.toString());
}

// The line above a C or C++ function written `Type::name(` at a line's
// start, when it holds the return type (`QString` or `static QList<int>`
// alone on its line, or `template <typename T>`): no `(`, `)`, braces, `;`,
// `=`, `#` or `"`, not a label (`public:`), a list's line (`,`) nor a macro
// alone (`Q_OBJECT`). Else empty.
QString returnTypeAbove(Ends &ends, const Def &def, const QString &line)
{
    const qsizetype paren = line.indexOf(u'(');
    const QString head = line.left(paren).trimmed();
    if (paren <= 0 || head.contains(u' ') || !(head == def.name || head.endsWith(u"::"_s + def.name))) {
        return {};
    }
    int opens = 0;
    const QString above = ends.shown(def.line - 1, &opens).simplified();
    static const QRegularExpression macro(uR"re(^[A-Z][A-Z0-9_]*$)re"_s);
    static const QRegularExpression notAType(uR"re([(){};=#"])re"_s);
    const bool type = !above.isEmpty() && !above.contains(notAType) && !above.endsWith(u':')
        && !above.endsWith(u',') && !macro.match(above).hasMatch();
    return type ? above : QString();
}

// A definition's first line, line `def.line` of `ends`' file, as the
// name's answer shows it: without its comments, each run of spaces made
// one, cut at MaxFirstLine.
// - While a `(` or `[` is left open (outside strings), the next lines are
//   joined to it, so a signature spread over lines (`async fn stream(` then
//   a parameter on each line) reads as one.
// - A function's body on the same line (`int size() const { return n; }`)
//   says how, not what: only its `{` is kept.
// - In C and C++, a return type on the line above is put before it.
// Empty when it says no more than "keyword name" before it does: when its
// only other words are ones like `pub` (`class Shape {`, `def load():`,
// `Red,`, `pub struct Dialog {`).
QString firstLineText(Ends &ends, const Def &def, const QString &language)
{
    QString text;
    int open = 0;
    for (int row = 0; row < MaxFirstLineRows && text.size() <= MaxFirstLine; ++row) {
        int opens = 0;
        const QString part = ends.shown(def.line + row, &opens).simplified();
        if (part.isEmpty()) {
            continue;
        }
        text += text.isEmpty() ? part : u' ' + part;
        open += opens;
        if (open <= 0) {
            break;
        }
    }
    // No space inside the brackets, left by a line break (`stream( &self,`)
    // or a blanked comment (`area( int scale)`).
    text.replace(u"( "_s, u"("_s).replace(u"[ "_s, u"["_s).replace(u" )"_s, u")"_s).replace(u" ]"_s, u"]"_s);
    if (def.isFunction() && text.endsWith(u'}')) {
        // Back from the last `}` to the `{` that opens it.
        int depth = 0;
        for (qsizetype i = text.size() - 1; i >= 0; --i) {
            if (text.at(i) == u'}') {
                ++depth;
            } else if (text.at(i) == u'{' && --depth == 0) {
                text = text.left(i + 1);
                break;
            }
        }
    }
    if (language == u"c"_s && def.isFunction()) {
        if (const QString type = returnTypeAbove(ends, def, text); !type.isEmpty()) {
            text = type + u' ' + text;
        }
    }
    bool more = false;
    for (qsizetype i = 0; i < text.size() && !more;) {
        if (!isWordChar(text.at(i))) {
            ++i;
            continue;
        }
        const qsizetype start = i;
        while (i < text.size() && isWordChar(text.at(i))) {
            ++i;
        }
        const QStringView word = QStringView(text).mid(start, i - start);
        more = word != def.keyword && word != def.name && !saysNothing(word);
    }
    if (!more) {
        return {};
    }
    if (text.size() > MaxFirstLine) {
        text = text.left(MaxFirstLine - 1) + u'…';
    }
    return text;
}

}

// "fn grow (of Tree) is defined at src/lib.rs:10-12", a line for each of
// `ids`, with why it's reached without its name being written, if it is.
// With `firstLines`, and at most MaxFirstLines of them, each is followed by
// its first line as written (a signature's whole), indented ("  pub fn
// grow(&mut self, by: u32) {"), so an agent can often decide without
// opening the file. Not in Kognit.
QString CodeMap::Data::definedAt(const QList<int> &ids, bool firstLines) const
{
    QString out;
    firstLines = firstLines && ids.size() <= MaxFirstLines;
    // Each file read for where its definitions end once. Not in Kognit.
    std::map<int, std::unique_ptr<Ends>> ends;
    for (const int id : ids) {
        const Def &d = defs.at(id);
        const QString of = !d.owners.isEmpty() ? u" (of "_s + d.owners.first() + u')'
            : !d.inside.isEmpty()                ? u" (in "_s + d.inside + u')'
                                                 : QString();
        std::unique_ptr<Ends> &fileEnds = ends[d.file];
        if (!fileEnds) {
            fileEnds = std::make_unique<Ends>(files.at(d.file), defs);
        }
        out += d.keyword + u' ' + d.name + of + u" is defined at "_s + files.at(d.file).rel + u':' + linesText(d.line, fileEnds->of(id));
        if (!d.reachedBy.isEmpty()) {
            out += u" ("_s + d.reachedBy + u')';
        }
        out += u'\n';
        if (firstLines) {
            const QString first = firstLineText(*fileEnds, d, files.at(d.file).language);
            if (!first.isEmpty()) {
                out += u"  "_s + first + u'\n';
            }
        }
    }
    return out;
}

namespace
{
// A GDScript script's `class_name`, or empty.
QString gdscriptClassName(const QString &text)
{
    static const QRegularExpression className(uR"re(^class_name\s+(\w+))re"_s, QRegularExpression::MultilineOption);
    return className.match(text).captured(1);
}

// Whether a type is one that can be extended: a class, struct, trait,
// interface…, a GDScript script's `class_name`, a QML file's type (Go's and
// TypeScript's `type` is no class).
bool extensible(const Def &def, const QString &language)
{
    return TypeWords.contains(def.keyword) || def.keyword == u"class_name"_s || (def.keyword == u"type"_s && language == u"qml"_s);
}
} // namespace

QList<Extender> CodeMap::Data::extendersOf(const QList<int> &ids) const
{
    // What to look for, breadth first: a type's name (and a GDScript
    // script's path), its language, and the name to say it was found
    // through (empty for those asked about).
    struct Base {
        QString name;
        QString path;
        QString language;
        QString through;
        int depth = 0;
    };
    QList<Base> bases;
    const auto scriptBase = [&](int f, const QString &through) {
        const FileEntry &file = files.at(f);
        return Base{gdscriptClassName(file.text), file.rel, file.language, through, 0};
    };
    for (const int id : ids) {
        const Def &d = defs.at(id);
        const FileEntry &file = files.at(d.file);
        if (d.keyword == u"class_name"_s) {
            bases.append(scriptBase(d.file, QString()));
        } else if (extensible(d, file.language)) {
            bases.append({d.name, QString(), file.language, QString(), 0});
        } else if (d.isFunction() && file.rel.endsWith(u".gd"_s) && d.depth == 0) {
            // A script is a class: its functions are overridden in the
            // scripts that extend it.
            bases.append(scriptBase(d.file, QString()));
        } else if (d.isFunction() && !d.owners.isEmpty()) {
            bases.append({d.owners.first(), QString(), file.language, QString(), 0});
        }
    }
    static const QRegularExpression extendsLine(uR"re(^(?:class_name\s+\w+\s+)?extends\s+(?:"(?:res://)?([^"]+)"|([A-Za-z_][\w.]*)))re"_s,
                                                QRegularExpression::MultilineOption);
    QList<Extender> found;
    QSet<std::pair<int, int>> seen;
    QSet<QString> looked;
    for (qsizetype b = 0; b < bases.size() && found.size() < MaxExtenders; ++b) {
        const Base base = bases.at(b);
        const QString key = base.name + u'\n' + base.path;
        if (looked.contains(key)) {
            continue;
        }
        looked.insert(key);
        // The base as a GDScript `extends` names it: its class_name, or its
        // path from the project's folder.
        const auto namesScript = [&](const QString &path, const QString &name) {
            if (!path.isEmpty()) {
                return !base.path.isEmpty() && (path == base.path || base.path.endsWith(QString(u'/' + path)));
            }
            return !base.name.isEmpty() && name.sliced(name.lastIndexOf(u'.') + 1) == base.name;
        };
        const auto add = [&](int f, int line, const QString &label, const QString &name, const QString &path) {
            if (found.size() >= MaxExtenders || seen.contains({f, line})) {
                return;
            }
            seen.insert({f, line});
            found.append({f, line, label, name, path, base.through, base.depth});
            bases.append({name, path, files.at(f).language, name.isEmpty() ? fileNameOf(path) : name, base.depth + 1});
        };
        for (qsizetype f = 0; f < files.size(); ++f) {
            const FileEntry &file = files.at(f);
            if (file.language.isEmpty() || !languageFriends(base.language, file.language)) {
                continue;
            }
            const bool gdscript = file.rel.endsWith(u".gd"_s);
            const QString fileBaseName = gdscript && !base.path.isEmpty() ? fileNameOf(base.path) : QString();
            if ((base.name.isEmpty() || !file.text.contains(base.name)) && (fileBaseName.isEmpty() || !file.text.contains(fileBaseName))) {
                continue;
            }
            if (gdscript) {
                // The script itself: `extends Enemy`, `extends "res://enemy.gd"`.
                if (const QRegularExpressionMatch m = extendsLine.match(file.text); m.hasMatch() && namesScript(m.captured(1), m.captured(2))) {
                    const QString name = gdscriptClassName(file.text);
                    // The line of the `extends`, after a `class_name` line.
                    const int line = int(QStringView(file.text).left(m.capturedStart(m.captured(1).isEmpty() ? 2 : 1)).count(u'\n')) + 1;
                    add(int(f), line, name.isEmpty() ? QString(u"script "_s + fileNameOf(file.rel)) : QString(u"class_name "_s + name), name, file.rel);
                }
            }
            const QList<QStringView> lines = linesOf(file.text);
            if (file.language == u"rs"_s) {
                for (qsizetype l = 0; l < lines.size(); ++l) {
                    if (!lines.at(l).contains(base.name)) {
                        continue;
                    }
                    const auto [trait, type] = implTraitFor(lines.at(l));
                    if (!type.isEmpty() && trait == base.name) {
                        add(int(f), int(l + 1), u"impl "_s + trait + u" for "_s + type, type, QString());
                    }
                }
            }
            // A type whose header names it among its bases.
            for (int d = file.defsBegin; d < file.defsEnd; ++d) {
                const Def &def = defs.at(d);
                if (!extensible(def, file.language) || def.keyword == u"class_name"_s || def.line < 1 || def.line > lines.size()) {
                    continue;
                }
                const QStringView first = lines.at(def.line - 1);
                bool extends = false;
                if (file.language == u"py"_s) {
                    extends = def.keyword == u"class"_s && pythonBases(first).contains(base.name);
                } else if (def.keyword == u"type"_s) {
                    // A QML file built on it: `Enemy {` as its root.
                    QStringView root = first.trimmed();
                    root = root.left(root.indexOf(u'{') >= 0 ? root.indexOf(u'{') : 0).trimmed();
                    extends = !root.isEmpty() && root.sliced(root.lastIndexOf(u'.') + 1) == base.name;
                } else {
                    // The header up to the body's `{` (or a `;`), over at
                    // most 4 lines, without comments. A GDScript class's
                    // is its line, and the next if it's an `extends`.
                    QString header;
                    if (gdscript) {
                        header = first.toString();
                        if (def.line < lines.size() && trimStart(lines.at(def.line)).startsWith(u"extends ")) {
                            header += u' ' + lines.at(def.line).toString();
                        }
                    }
                    for (int l = def.line; !gdscript && l <= lines.size() && l < def.line + 4; ++l) {
                        QStringView text = lines.at(l - 1);
                        if (!file.comment.isEmpty() && text.indexOf(file.comment) >= 0) {
                            text = text.left(text.indexOf(file.comment));
                        }
                        const qsizetype end = text.indexOf(u'{') >= 0 ? text.indexOf(u'{') : text.indexOf(u';');
                        header += (end >= 0 ? text.left(end) : text) + u' ';
                        if (end >= 0) {
                            break;
                        }
                    }
                    // Its own name, after its keyword.
                    const qsizetype keywordAt = header.indexOf(def.keyword);
                    qsizetype nameAt = -1;
                    for (qsizetype i = header.indexOf(def.name, keywordAt < 0 ? 0 : keywordAt + def.keyword.size()); i >= 0;
                         i = header.indexOf(def.name, i + 1)) {
                        const qsizetype end = i + def.name.size();
                        if ((i == 0 || !isWordChar(header.at(i - 1))) && (end >= header.size() || !isWordChar(header.at(end)))) {
                            nameAt = i;
                            break;
                        }
                    }
                    if (nameAt >= 0) {
                        const QStringView afterName = QStringView(header).sliced(nameAt + def.name.size());
                        // A GDScript class may extend a script by its path.
                        static const QRegularExpression byPath(uR"re(\bextends\s+"(?:res://)?([^"]+)")re"_s);
                        const QRegularExpressionMatch m = gdscript ? byPath.matchView(afterName) : QRegularExpressionMatch();
                        extends = m.hasMatch() ? namesScript(m.captured(1), QString()) : namesBase(afterName, base.name);
                    }
                }
                if (extends) {
                    add(int(f), def.line, def.keyword + u' ' + def.name, def.name, QString());
                }
            }
        }
    }
    // Those extending it directly first, then each step further, each by
    // file and line.
    std::stable_sort(found.begin(), found.end(), [&](const Extender &a, const Extender &b) {
        if (a.depth != b.depth) {
            return a.depth < b.depth;
        }
        const QString &aRel = files.at(a.file).rel;
        const QString &bRel = files.at(b.file).rel;
        return aRel != bRel ? aRel < bRel : a.line < b.line;
    });
    return found;
}

QList<int> CodeMap::Data::overridersOf(const QList<int> &ids, const QList<Extender> &extenders) const
{
    QList<int> found;
    for (const int id : ids) {
        const Def &d = defs.at(id);
        if (!d.isFunction()) {
            continue;
        }
        const auto it = byName.find(d.name);
        if (it == byName.end()) {
            continue;
        }
        for (const int other : it->second) {
            const Def &o = defs.at(other);
            if (other == id || !o.isFunction() || found.contains(other) || ids.contains(other)) {
                continue;
            }
            const bool inOne = std::any_of(extenders.cbegin(), extenders.cend(), [&](const Extender &e) {
                // A script's own function, or a method of the type.
                if (!e.path.isEmpty() && o.file == e.file) {
                    return o.depth == 0;
                }
                return !e.name.isEmpty() && o.owners.contains(e.name) && languageFriends(files.at(e.file).language, files.at(o.file).language);
            });
            if (inOne) {
                found.append(other);
            }
        }
    }
    return found;
}

QString CodeMap::Data::extendersText(const QList<int> &ids) const
{
    const QList<Extender> extenders = extendersOf(ids);
    if (extenders.isEmpty()) {
        return QString();
    }
    QString out;
    const QList<int> overriders = overridersOf(ids, extenders);
    const bool methods = std::all_of(ids.cbegin(), ids.cend(), [&](int id) {
        return defs.at(id).isFunction();
    });
    if (!methods) {
        out += u"Extended by (by name):\n"_s;
        for (const Extender &e : extenders) {
            out += u"- "_s + e.label + u" at "_s + files.at(e.file).rel + u':' + QString::number(e.line);
            if (!e.through.isEmpty()) {
                out += u" (through "_s + e.through + u')';
            }
            out += u'\n';
        }
        if (extenders.size() >= MaxExtenders) {
            out += u"(and maybe more: the first "_s + QString::number(MaxExtenders) + u" are shown)\n"_s;
        }
    }
    if (!overriders.isEmpty()) {
        out += u"Overridden by (by name, in what extends its type):\n"_s;
        for (const int o : overriders) {
            const Def &d = defs.at(o);
            const QString of = !d.owners.isEmpty() ? u" (of "_s + d.owners.first() + u')' : QString();
            out += u"- "_s + d.keyword + u' ' + d.name + of + u" at "_s + files.at(d.file).rel + u':' + QString::number(d.line) + u'\n';
        }
    }
    return out;
}

QString CodeMap::Data::aboutImplementations(const QString &asked, const QString &notFound) const
{
    QString error;
    const std::optional<QList<int>> ids = definitionsNamed(asked, &error);
    if (!ids) {
        return notFound.isEmpty() ? error : QString(error + u' ' + notFound);
    }
    QString out = definedAt(*ids);
    const QString found = extendersText(*ids);
    if (found.isEmpty()) {
        out += u"Nothing in the files read extends or overrides it, by name.\n"_s;
    } else {
        out += found;
    }
    out += Caveat;
    return out;
}

// Whether `asked` (or `Owner::name`) is defined: the lookup alone, without
// definitionsNamed's near misses. Not in Kognit.
bool CodeMap::Data::defines(const QString &asked) const
{
    const auto [owner, name] = ownerAndName(asked);
    const auto all = byName.find(name);
    if (all == byName.cend()) {
        return false;
    }
    if (!owner) {
        return true;
    }
    return std::any_of(all->second.cbegin(), all->second.cend(), [&](int d) {
        return defs.at(d).owners.contains(*owner);
    });
}

namespace
{
// A short answer names at most this many places, then "and N more".
constexpr int MaxBriefPlaces = 5;

// `items` joined with ", ", the first MaxBriefPlaces of them, then "and N
// more".
QString briefList(const QStringList &items)
{
    QString out = items.mid(0, MaxBriefPlaces).join(u", "_s);
    if (items.size() > MaxBriefPlaces) {
        out += u" and "_s + QString::number(items.size() - MaxBriefPlaces) + u" more"_s;
    }
    return out;
}
}

// The short answer for a search (TASKLIST item 56): where `asked` is
// defined and which files use it, as reportOf counts them. Not in Kognit.
CodeMap::NameBrief CodeMap::Data::briefAboutName(const QString &asked) const
{
    CodeMap::NameBrief brief;
    QString error;
    const std::optional<QList<int>> ids = definitionsNamed(asked, &error);
    if (!ids) {
        return brief;
    }
    const NameReport report = reportOf(*ids);
    std::map<int, std::unique_ptr<Ends>> ends;
    QStringList places;
    for (const int id : report.defs) {
        const Def &d = defs.at(id);
        std::unique_ptr<Ends> &fileEnds = ends[d.file];
        if (!fileEnds) {
            fileEnds = std::make_unique<Ends>(files.at(d.file), defs);
        }
        const int last = fileEnds->of(id);
        brief.defs.append({files.at(d.file).rel, d.line, last});
        places.append(files.at(d.file).rel + u':' + linesText(d.line, last));
    }
    quint32 uses = 0;
    for (const FileUses &user : report.users) {
        uses += user.uses;
        brief.usedIn.append(files.at(user.file).rel);
    }
    const Def &first = defs.at(report.defs.first());
    QString &text = brief.text;
    text = u'`' + asked.trimmed() + u"` ("_s + first.keyword + u") is defined "_s;
    text += places.size() == 1 ? QString(u"at "_s + places.first()) : QString(plural(places.size(), u"time"_s) + u": "_s + briefList(places));
    if (uses > 0) {
        text += u" and used "_s + plural(uses, u"time"_s) + u" in "_s + plural(brief.usedIn.size(), u"file"_s) + u": "_s + briefList(brief.usedIn);
    } else if (!report.named.isEmpty()) {
        text += u", never called but named in "_s + plural(report.named.size(), u"file"_s);
    } else {
        text += u" and used nowhere else"_s;
    }
    text += u" (by name).\ncode_map name="_s + asked.trimmed() + u" gives the rest."_s;
    return brief;
}

// Where a function's name is written with no call, for the functions `ids`:
// each file with the line numbers.
QList<std::pair<int, QList<int>>> CodeMap::Data::namedWithoutACall(const QList<int> &ids) const
{
    QList<std::pair<int, QList<int>>> rows;
    for (qsizetype f = 0; f < files.size(); ++f) {
        const FileEntry &file = files.at(f);
        // The first of the definitions this file can reach.
        const Def *def = nullptr;
        std::optional<std::pair<QString, Form>> written;
        for (const int d : ids) {
            written = writtenAs(defs.at(d), int(f));
            if (written) {
                def = &defs.at(d);
                break;
            }
        }
        if (!def) {
            continue;
        }
        const Form form = written->second;
        // The lines that name it and do not call it, less the definitions'
        // own. After a `.` it is something else's, for a function that stands
        // alone.
        QList<int> lines;
        for (const int line : linesWith(
                 file,
                 written->first,
                 [&](bool dotted, Follow follow, QStringView qualifier) {
                     return follow != Follow::Call && !(dotted && form == Form::PlainCall) && !foreign(*def, qualifier);
                 },
                 {},
                 definingLines(int(f), written->first))) {
            if (lines.size() < MaxLinesKept) {
                lines.append(line);
            }
        }
        if (!lines.isEmpty()) {
            rows.append({int(f), lines});
        }
    }
    return rows;
}

// The function line `line` of a file is in (its place in defs), or -1.
// `lines` is the file's text by line. The scanner sees where a function
// starts, not where it ends, so the end is read from the indentation: a
// function holds the line if every line between them is indented deeper
// than the function's own first line. That finds the outer function for a
// line after an inner one has ended, and none at all for code at the top of
// the file.
int CodeMap::Data::functionAt(int file, const QList<QStringView> &lines, int line) const
{
    const FileEntry &entry = files.at(file);
    const auto indentAt = [&](int l) {
        return l >= 1 && l <= lines.size() ? indentOf(lines.at(l - 1)) : 0;
    };
    // A function written on one line holds its own line.
    for (int id = entry.defsBegin; id < entry.defsEnd; ++id) {
        if (defs.at(id).line == line && defs.at(id).isFunction()) {
            return id;
        }
    }
    // Walk up from the line. `floor` is the least indentation seen on the
    // way: a function whose first line is not left of all of it has ended
    // before the line.
    int floor = indentAt(line);
    int above = line;
    for (int id = entry.defsEnd - 1; id >= entry.defsBegin; --id) {
        const Def &def = defs.at(id);
        if (def.line >= line) {
            continue;
        }
        for (int l = above - 1; l > def.line; --l) {
            const QStringView text = l >= 1 && l <= lines.size() ? lines.at(l - 1) : QStringView();
            if (countsForIndentation(text, entry.comment)) {
                floor = std::min(floor, indentOf(text));
            }
        }
        above = def.line;
        if (floor == 0) {
            return -1; // nothing can be left of the left edge
        }
        const int indent = indentAt(def.line);
        if (def.isFunction() && indent < floor) {
            return id;
        }
        floor = std::min(floor, indent);
    }
    return -1;
}

// What `def`, a function, calls: the project's own functions and macros
// named in its body, which runs from its line to the next definition that is
// no deeper.
QList<Callee> CodeMap::Data::callsOf(const Def &def) const
{
    const FileEntry &file = files.at(def.file);
    std::optional<int> end;
    for (const Def &d : defs) {
        if (d.file == def.file && d.line > def.line && d.depth <= def.depth) {
            end = end ? std::min(*end, d.line) : d.line;
        }
    }
    const QList<QStringView> lines = linesOf(file.text);
    QStringList body;
    // It also ends where its indentation does: a function nested in another
    // ends before the rest of the outer one. Not in Kognit.
    const int own = def.line >= 1 && def.line <= lines.size() ? indentOf(lines.at(def.line - 1)) : 0;
    bool deeper = false;
    for (qsizetype l = def.line - 1; l < lines.size() && (!end || l < *end - 1); ++l) {
        if (l > def.line - 1 && countsForIndentation(lines.at(l), file.comment)) {
            if (indentOf(lines.at(l)) > own) {
                deeper = true;
            } else if (deeper) {
                break;
            }
        }
        body.append(lines.at(l).toString());
    }
    std::map<QString, quint32> called;
    eachWord(body.join(u'\n'), file.comment, file.language, file.types, [&](QStringView view, int, bool dotted, Follow follow, QStringView qualifier) {
        // Its own name is its definition (on the first line), or far more
        // often another type's method of the same name (`self.items.len()`
        // inside `len`) than a call of itself.
        if (view == def.name) {
            return;
        }
        const auto found = byName.find(view.toString());
        if (found == byName.cend()) {
            return;
        }
        // A call of one of the project's functions, written the way that
        // function is called, where its type (if any) is known.
        const bool isCall = std::any_of(found->second.cbegin(), found->second.cend(), [&](int id) {
            const Def &d = defs.at(id);
            return (d.form == Form::PlainCall || d.form == Form::AnyCall || d.form == Form::Macro) && formMatches(d.form, dotted, follow)
                && !foreign(d, qualifier) && !outOfSight(d, def.file) && sees(def.file, d)
                && (d.owners.isEmpty() || d.file == def.file || std::any_of(d.owners.cbegin(), d.owners.cend(), [&](const QString &owner) {
                        return file.words.contains(owner);
                    }));
        });
        if (isCall) {
            ++called[found->first];
        }
    }, def.line);
    QList<Callee> calls;
    for (const auto &[name, count] : called) {
        calls.append({name, byName.at(name), count});
    }
    // Most called first; the sort keeps the names in order within one count.
    std::stable_sort(calls.begin(), calls.end(), [](const Callee &a, const Callee &b) {
        return a.count > b.count;
    });
    return calls;
}

// A path as asked for: spaces and leading `./` taken off.
QString askedPath(const QString &rel)
{
    QString wanted = rel.trimmed();
    while (wanted.startsWith(u"./"_s)) {
        wanted.remove(0, 2);
    }
    return wanted;
}

// One file, as data: what it defines (and how used each is), which files it
// leans on, and which lean on it. None if `rel` is not a file that was read.
std::optional<FileReport> CodeMap::Data::fileReport(const QString &rel) const
{
    const QString wanted = askedPath(rel);
    int index = -1;
    for (qsizetype f = 0; f < files.size() && index < 0; ++f) {
        if (files.at(f).rel == wanted) {
            index = int(f);
        }
    }
    if (index < 0) {
        return std::nullopt;
    }
    FileReport report;
    report.file = index;
    for (int id = files.at(index).defsBegin; id < files.at(index).defsEnd; ++id) {
        const Def &d = defs.at(id);
        // A function never called in the text may still be handed over by
        // name (`addEventListener('click', save)`). A count that may belong
        // to another definition of the same name has to say so.
        report.defines.append({id, usesOf(d), d.isFunction() ? passedByName(d) : 0, int(byName.at(d.name).size() - 1), 0});
    }
    // The maybes: a method's uses where its type is never named.
    using Maybes = std::map<int, std::pair<quint32, QStringList>>;
    Maybes maybeBy;
    for (Defined &defined : report.defines) {
        const Def &d = defs.at(defined.def);
        if (d.owners.isEmpty()) {
            continue;
        }
        for (qsizetype f = 0; f < files.size(); ++f) {
            // (A file with a method of this name of its own calls that one.)
            if (f == index || outOfSight(d, int(f)) || usesIn(d, int(f)) > 0 || definesOwn(d, int(f), d.name)) {
                continue;
            }
            const auto written = writtenAs(d, int(f));
            const quint32 here = written ? counted(d, int(f), written->first, written->second) + aliasUses(d, int(f)) : 0;
            defined.maybe += here;
            // Only names defined once tie two files.
            if (here > 0 && byName.at(d.name).size() == 1) {
                maybeBy[int(f)].first += here;
            }
        }
    }
    // Names with a single definition tie two files together; a name defined
    // in several places cannot say which file is meant. (A JavaScript
    // module's own things can: the import says which.) For each other file:
    // how many uses, and the names imported.
    using Ties = std::map<int, std::pair<quint32, QStringList>>;
    Ties leansOn;
    Ties usedBy;
    for (const Def &d : defs) {
        if (!d.inModule && byName.at(d.name).size() != 1) {
            continue;
        }
        // A module's name ties a file to wherever `mod x;` is written
        // (usually main.rs), not to the module's own file; that tie shows
        // through the things the module defines instead.
        if (d.form == Form::Path) {
            continue;
        }
        if (d.file == index) {
            for (qsizetype f = 0; f < files.size(); ++f) {
                if (f == index || !mayTie(d.file, int(f))) {
                    continue;
                }
                if (const quint32 uses = usesIn(d, int(f))) {
                    usedBy[int(f)].first += uses;
                }
            }
        } else if (mayTie(d.file, index)) {
            if (const quint32 uses = usesIn(d, index)) {
                leansOn[d.file].first += uses;
            }
        }
    }
    // What the `import` statements say: a tie that is written down, whether
    // or not a use was counted.
    for (qsizetype f = 0; f < files.size(); ++f) {
        const auto &module = files.at(f).module;
        if (!module) {
            continue;
        }
        for (const Imports::Import &import : module->imports) {
            QStringList *names = nullptr;
            if (import.target && f == index && *import.target != index) {
                names = &leansOn[*import.target].second;
            } else if (import.target && *import.target == index && f != index) {
                names = &usedBy[int(f)].second;
            } else if (!import.target && f == index && !import.optional) {
                // (A guess that led to no file is not a package.)
                report.outside.append(import.source);
                continue;
            } else {
                continue;
            }
            for (const auto &[theirs, ours] : import.names) {
                names->append(theirs);
            }
            if (import.whole) {
                names->append(u"everything"_s);
            }
        }
    }
    report.outside.sort();
    report.outside.removeDuplicates();
    // Most uses first; then by path.
    const auto inOrder = [&](const Ties &ties) {
        QList<Tie> list;
        for (const auto &[file, tie] : ties) {
            QStringList names = tie.second;
            names.sort();
            names.removeDuplicates();
            list.append({file, tie.first, names});
        }
        std::stable_sort(list.begin(), list.end(), [&](const Tie &a, const Tie &b) {
            return a.uses != b.uses ? a.uses > b.uses : files.at(a.file).rel < files.at(b.file).rel;
        });
        return list;
    };
    report.leansOn = inOrder(leansOn);
    report.usedBy = inOrder(usedBy);
    for (const Tie &tie : inOrder(maybeBy)) {
        // A file already among the sure users says nothing new.
        if (std::none_of(report.usedBy.cbegin(), report.usedBy.cend(), [&](const Tie &sure) {
                return sure.file == tie.file;
            })) {
            report.maybeBy.append(tie);
        }
    }
    return report;
}

// fileReport written out, for the agent's tool.
QString CodeMap::Data::aboutFile(const QString &rel, int fromLine, int toLine) const
{
    const std::optional<FileReport> report = fileReport(rel);
    if (!report) {
        return u"`"_s + askedPath(rel) + u"` is not among the files read (code, or a scene or page that names code). Give the path from the project folder."_s;
    }
    QString out = files.at(report->file).rel + u'\n';
    Ends ends(files.at(report->file), defs);
    // A big file's outline is long (a 30,000-line script has 1,900
    // definitions): at most this many rows, and the rest asked for by line.
    constexpr qsizetype MaxRows = 250;
    const bool ranged = fromLine > 0 || toLine > 0;
    QList<Defined> shown;
    for (const Defined &defined : report->defines) {
        const int line = defs.at(defined.def).line;
        if ((fromLine <= 0 || line >= fromLine) && (toLine <= 0 || line <= toLine)) {
            shown.append(defined);
        }
    }
    if (report->defines.isEmpty()) {
        out += u"\nDefines nothing the code map recognises.\n"_s;
    } else if (shown.isEmpty()) {
        out += u"\nDefines "_s + QString::number(report->defines.size()) + u", none of them between those lines.\n"_s;
    } else {
        out += u"\nDefines "_s + QString::number(report->defines.size())
            + (ranged ? u", "_s + QString::number(shown.size()) + u" of them between lines "_s + (fromLine > 0 ? QString::number(fromLine) : u"1"_s)
                       + u" and "_s + (toLine > 0 ? QString::number(toLine) : u"the end"_s)
                      : QString())
            + u":\n"_s;
        for (qsizetype row = 0; row < shown.size(); ++row) {
            const Defined &defined = shown.at(row);
            const Def &d = defs.at(defined.def);
            if (row == MaxRows) {
                out += u"(and "_s + QString::number(shown.size() - MaxRows) + u" more from line "_s + QString::number(d.line)
                    + u": ask again with `lines: \""_s + QString::number(d.line) + u"-\"`, or a smaller range)\n"_s;
                break;
            }
            QString note = defined.usesText();
            if (defined.sharing > 0) {
                note += u" of this name, shared with "_s + plural(defined.sharing, u"other definition"_s);
            }
            if (!d.inside.isEmpty()) {
                note += u", inside "_s + d.inside;
            }
            if (!d.reachedBy.isEmpty()) {
                note += u", "_s + d.reachedBy;
            }
            // `object Companion` is named by nobody: its count says nothing.
            if (d.reachedBy.startsWith(u"the companion object of "_s)) {
                note = d.reachedBy;
            }
            const int last = ends.of(defined.def);
            out += (last > d.line ? u"- lines "_s : u"- line "_s) + linesText(d.line, last) + u": "_s + d.keyword + u' ' + d.name + u" ("_s + note + u")\n"_s;
        }
    }
    // A page of a big file's outline is asked for after the first: the
    // file's ties to others came with that one. Not in Kognit.
    if (ranged) {
        out += u"\n(What it uses and what uses it come without `lines`.)\n"_s + Caveat;
        return out;
    }
    for (const auto &[title, ties] : {std::make_pair(u"Uses code from"_s, &report->leansOn), std::make_pair(u"Used by"_s, &report->usedBy),
                                       std::make_pair(u"Maybe also used by"_s, &report->maybeBy)}) {
        if (ties->isEmpty()) {
            if (ties != &report->maybeBy) {
                out += u'\n' + title + u": no other file.\n"_s;
            }
            continue;
        }
        if (ties == &report->maybeBy) {
            out += u"\nMaybe also used by "_s + plural(ties->size(), u"file"_s) + (ties->size() == 1 ? u" that never names"_s : u" that never name"_s)
                + u" the type (it may be inferred, as in Kotlin, or these are another type's methods of the same names):\n"_s;
            for (qsizetype i = 0; i < ties->size() && i < 30; ++i) {
                out += u"- "_s + files.at(ties->at(i).file).rel + u": "_s + plural(ties->at(i).uses, u"use"_s) + u'\n';
            }
            if (ties->size() > 30) {
                out += u"(and "_s + QString::number(ties->size() - 30) + u" more)\n"_s;
            }
            continue;
        }
        out += u'\n' + title + u' ' + plural(ties->size(), u"file"_s) + u":\n"_s;
        constexpr qsizetype Max = 30;
        for (qsizetype i = 0; i < ties->size() && i < Max; ++i) {
            out += u"- "_s + files.at(ties->at(i).file).rel + u": "_s + ties->at(i).text() + u'\n';
        }
        if (ties->size() > Max) {
            out += u"(and "_s + QString::number(ties->size() - Max) + u" more)\n"_s;
        }
    }
    if (!report->outside.isEmpty()) {
        const QString more = report->outside.size() > MaxNamesShown ? u" and "_s + QString::number(report->outside.size() - MaxNamesShown) + u" more"_s : QString();
        out += u"\nAlso imports from outside the files read (packages): "_s + report->outside.mid(0, MaxNamesShown).join(u", "_s) + more + u".\n"_s;
    }
    out += Caveat;
    return out;
}

// The suspects: definitions nothing mentions, by file. `under` keeps only
// files whose path starts with it.
QString CodeMap::Data::unusedReport(const QString &underText) const
{
    const QString under = askedPath(underText);
    QList<int> shown;
    for (const int d : suspects()) {
        if (under.isEmpty() || files.at(defs.at(d).file).rel.startsWith(under)) {
            shown.append(d);
        }
    }
    QStringList loneFiles;
    for (const int f : notImported()) {
        if (under.isEmpty() || files.at(f).rel.startsWith(under)) {
            loneFiles.append(files.at(f).rel);
        }
    }
    const auto lonePart = [&]() {
        if (loneFiles.isEmpty()) {
            return QString();
        }
        constexpr qsizetype MaxFiles = 60;
        QString part = u"\nFiles nothing here imports ("_s + QString::number(loneFiles.size())
            + u"): entry points (a page, a script a command runs, a configuration file, a component a framework finds by itself) or dead files.\n"_s;
        for (qsizetype i = 0; i < loneFiles.size() && i < MaxFiles; ++i) {
            part += u"- "_s + loneFiles.at(i) + u'\n';
        }
        if (loneFiles.size() > MaxFiles) {
            part += u"(and "_s + QString::number(loneFiles.size() - MaxFiles) + u" more)\n"_s;
        }
        return part;
    };
    if (shown.isEmpty()) {
        return u"Nothing looks unused: every definition's name appears somewhere else.\n"_s + lonePart() + Caveat;
    }
    constexpr qsizetype Max = 150;
    QString out = u"Possibly unused: "_s + plural(shown.size(), u"definition"_s)
        + u" that nothing else names (between JavaScript modules: that no file imports and uses).\n"_s + skippedNote();
    int file = -1;
    for (qsizetype i = 0; i < shown.size() && i < Max; ++i) {
        const Def &d = defs.at(shown.at(i));
        if (d.file != file) {
            file = d.file;
            out += u'\n' + files.at(file).rel + u'\n';
        }
        out += u"- line "_s + QString::number(d.line) + u": "_s + d.keyword + u' ' + d.name;
        // A method of a class built on someone else's: that class may call
        // it. Not in Kognit.
        QStringList outside;
        for (const QString &base : d.bases) {
            const auto defined = byName.find(base);
            if (defined == byName.cend() || std::none_of(defined->second.cbegin(), defined->second.cend(), [&](int id) {
                    return defs.at(id).keyword == u"class"_s;
                })) {
                outside.append(base);
            }
        }
        if (!outside.isEmpty()) {
            out += u" (may override a method of "_s + outside.join(u", "_s) + u", which isn't defined here)"_s;
        }
        out += u'\n';
    }
    if (shown.size() > Max) {
        out += u"\n(and "_s + QString::number(shown.size() - Max) + u" more: narrow it with `under`)\n"_s;
    }
    out += u"\nThese are suspects, not proof: check each before removing it. Code can be reached without its name appearing (through a trait or "
           u"interface, by a framework, from another project that uses this one as a library, by a name built at run time). Left out already: tests, "
           u"trait methods and overrides, constructors, `main`, modules, generated code (a form designer's files), event handlers with a `Handles` "
           u"clause, code under an annotation a framework reads, names an engine calls (GDScript's `_ready`, Python's `__init__`, Unity's `Update`), a "
           u"test runner's set-up and hooks (`setUp`, `pytest_…`, Go's benchmarks), Django's hooks (`get_queryset`, `clean_<field>`, `Meta`), the "
           u"lifecycle methods of web components, React, Vue, Angular and Lit, third-party code (`vendor/`), and what a JavaScript file that nothing "
           u"imports exports (a page, a configuration file, a library's front door).\n"_s;
    out += lonePart();
    out += Caveat;
    return out;
}

// ---- The public face ---------------------------------------------------

// Whether `rel` is a Markdown file, read only for the scripts it names.
bool isDoc(const QString &rel)
{
    const QString ext = extensionOf(rel);
    return ext == u"md"_s || ext == u"markdown"_s;
}

// Adds the file names of the scripts `text` names (`tools/fonts.py`,
// `build.mjs`) to `names`.
void addScriptNames(const QString &text, QSet<QString> &names)
{
    static const QRegularExpression script(uR"re(([A-Za-z0-9_.-]+\.(?:py|[cm]?js|jsx|tsx?))\b)re"_s);
    for (auto match = script.globalMatch(text); match.hasNext();) {
        names.insert(match.next().captured(1));
    }
}

// Whether the map reads the file `rel` (Markdown aside): code, or a file
// that names code.
static bool readsFile(const QString &rel)
{
    return !Outline::codeComment(rel).isEmpty() || MentionOnly.contains(extensionOf(rel)) || isBuildList(rel);
}

// The text in a file's bytes, or nothing when it isn't text the map reads:
// not UTF-8, or a squeezed library, which is not the project's code.
static std::optional<QString> codeText(const QString &rel, const QByteArray &bytes)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    QString text = decoder(bytes);
    if (decoder.hasError() || isMinified(rel, text)) {
        return std::nullopt;
    }
    return text;
}

// Reads the files at `paths` (inside `root`) and builds the map's data.
CodeMap::Data CodeMap::Data::read(const QString &root, const QStringList &paths)
{
    QList<FileEntry> files;
    QStringList skipped;
    QSet<QString> namedInDocs;
    QList<std::pair<QString, QString>> docs;
    qint64 total = 0;
    qint64 docBytes = 0;
    for (const QString &path : paths) {
        const QString rel = displayRel(root, path);
        if (isDoc(rel)) {
            QFile doc(path);
            if (doc.size() <= MaxFileBytes && doc.open(QIODevice::ReadOnly)) {
                const QString text = QString::fromUtf8(doc.readAll());
                addScriptNames(text, namedInDocs);
                if (docBytes + doc.size() <= MaxDocBytes) {
                    docBytes += doc.size();
                    docs.append({rel, text});
                }
            }
            continue;
        }
        if (!readsFile(rel)) {
            continue;
        }
        const qint64 size = QFileInfo(path).size();
        if (size > MaxFileBytes || total + size > MaxTotalBytes) {
            skipped.append(rel);
            continue;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const std::optional<QString> text = codeText(rel, file.readAll());
        if (!text) {
            continue;
        }
        total += size;
        files.append(FileEntry(rel, *text));
    }
    Data data = CodeMap::Data::fromFiles(std::move(files), skipped);
    data.namedInDocs = namedInDocs;
    data.docs = std::move(docs);
    return data;
}

CodeMap CodeMap::build(const QString &root)
{
    CodeMap map;
    map.d = std::make_shared<const Data>(Data::read(root, projectFiles(root)));
    return map;
}

CodeMap CodeMap::of(const QList<std::pair<QString, QString>> &sources)
{
    QList<FileEntry> files;
    QSet<QString> namedInDocs;
    QList<std::pair<QString, QString>> docs;
    for (const auto &[rel, text] : sources) {
        if (isDoc(rel)) {
            addScriptNames(text, namedInDocs);
            docs.append({rel, text});
        } else {
            files.append(FileEntry(rel, text));
        }
    }
    Data data = Data::fromFiles(std::move(files), {});
    data.namedInDocs = namedInDocs;
    data.docs = std::move(docs);
    CodeMap map;
    map.d = std::make_shared<const Data>(std::move(data));
    return map;
}

bool CodeMap::reads(const QString &rel)
{
    return !isDoc(rel) && readsFile(rel);
}

std::optional<QString> CodeMap::readable(const QString &rel, const QByteArray &bytes)
{
    if (!reads(rel) || bytes.size() > MaxFileBytes) {
        return std::nullopt;
    }
    return codeText(rel, bytes);
}

bool CodeMap::readsDoc(const QString &rel)
{
    return isDoc(rel);
}

std::optional<QString> CodeMap::readableDoc(const QString &rel, const QByteArray &bytes)
{
    if (!isDoc(rel) || bytes.size() > MaxFileBytes) {
        return std::nullopt;
    }
    return QString::fromUtf8(bytes);
}

// The map last built for `root`, built again only when a file has changed
// since. The lock is held while a map is built, so two that ask at once get
// the same one and not two. Only the open project's map is kept (a map holds
// the text of every file it read); tests keep a few, since they build maps of
// many folders.
std::shared_ptr<const CodeMap> CodeMap::shared(const QString &root)
{
    struct Kept {
        QString root;
        QByteArray fingerprint;
        std::shared_ptr<const CodeMap> map;
    };
    static QMutex lock;
    static QList<Kept> kept;
    constexpr qsizetype Keep = 4;
    const QString folder = QDir(root).absolutePath();
    const QStringList paths = projectFiles(folder);
    const QByteArray print = fingerprint(paths);
    const QMutexLocker locker(&lock);
    for (const Kept &k : std::as_const(kept)) {
        if (k.root == folder && k.fingerprint == print) {
            return k.map;
        }
    }
    CodeMap map;
    map.d = std::make_shared<const Data>(Data::read(folder, paths));
    auto shared = std::make_shared<const CodeMap>(map);
    kept.removeIf([&](const Kept &k) {
        return k.root == folder;
    });
    kept.append({folder, print, shared});
    if (kept.size() > Keep) {
        kept.removeFirst();
    }
    return shared;
}

bool CodeMap::isEmpty() const
{
    return !d || d->defs.isEmpty();
}

QString CodeMap::summary() const
{
    return d ? d->summary() : QString();
}

QString CodeMap::aboutName(const QString &name, const QString &notFound) const
{
    return d ? d->aboutName(name, notFound) : QString();
}

QString CodeMap::aboutImplementations(const QString &name, const QString &notFound) const
{
    return d ? d->aboutImplementations(name, notFound) : QString();
}

bool CodeMap::defines(const QString &name) const
{
    return d && d->defines(name);
}

CodeMap::NameBrief CodeMap::briefAboutName(const QString &name) const
{
    return d ? d->briefAboutName(name) : NameBrief();
}

QString CodeMap::searchedName(const QString &pattern)
{
    // `\bname\b` or `\<name\>` around it, `^` or `$` at its ends.
    static const QRegularExpression edges(uR"re(^\^?(?:\\b|\\<)?(.*?)(?:\\b|\\>)?\$?$)re"_s);
    // A keyword before it, with spaces as written or as a regex (`\s+`).
    static const QRegularExpression keyword(
        uR"re(^(?:pub\s+|export\s+|async\s+)?(?:fn|def|func|function|class|struct|enum|trait|interface|type|signal)(?:\s+|\\s[+*])(.*)$)re"_s);
    // `(` or `\(` after it, perhaps after spaces.
    static const QRegularExpression call(uR"re(^(.*?)(?:\s*|\\s\*)\\?\($)re"_s);
    // The name, perhaps after its owner (`Store::save`, `Store.save`,
    // `Store\.save`).
    static const QRegularExpression named(uR"re(^(?:([A-Za-z_][A-Za-z0-9_]*)(::|\\?\.))?([A-Za-z_][A-Za-z0-9_]*)$)re"_s);
    QString text = pattern.trimmed();
    for (const QRegularExpression *shape : {&edges, &keyword, &call, &edges}) {
        if (const QRegularExpressionMatch m = shape->match(text); m.hasMatch()) {
            text = m.captured(1);
        }
    }
    const QRegularExpressionMatch m = named.match(text);
    // A bare name of one or two letters (`id`, `x`) is no search for a
    // definition; with its owner (`KognitApp::ui`) it is.
    if (!m.hasMatch() || (m.captured(1).isEmpty() && m.captured(3).size() < 3)) {
        return {};
    }
    if (m.captured(1).isEmpty()) {
        return m.captured(3);
    }
    return m.captured(1) + (m.captured(2) == u"::"_s ? u"::"_s : u"."_s) + m.captured(3);
}

QString CodeMap::aboutFile(const QString &rel, int fromLine, int toLine) const
{
    return d ? d->aboutFile(rel, fromLine, toLine) : QString();
}

QString CodeMap::unusedReport(const QString &under) const
{
    return d ? d->unusedReport(under) : QString();
}

namespace
{

// How many lines a signature may run over (CodeMap::Definition::signature).
constexpr int MaxSignatureLines = 8;

// A function's signature: from `name` on line `line` (1-based) of `lines` to
// the `)` closing the first `(` after it, without comments, each run of
// spaces made one. Empty if it can't be read so.
QString signatureOf(const QList<QStringView> &lines, const QString &comment, int line, const QString &name)
{
    if (line < 1 || line > lines.size() || name.isEmpty()) {
        return {};
    }
    const auto isWord = [](QChar c) {
        return c.isLetterOrNumber() || c == u'_';
    };
    // The name as a word of its own, followed by `(`, perhaps after its
    // types (`load<T>(`).
    const QString first = withoutComment(lines.at(line - 1), comment).toString();
    qsizetype open = -1;
    qsizetype start = -1;
    for (qsizetype at = first.indexOf(name); at >= 0 && open < 0; at = first.indexOf(name, at + 1)) {
        const qsizetype end = at + name.size();
        if ((at > 0 && isWord(first.at(at - 1))) || (end < first.size() && isWord(first.at(end)))) {
            continue;
        }
        qsizetype i = end;
        while (i < first.size() && first.at(i).isSpace()) {
            ++i;
        }
        if (i < first.size() && first.at(i) == u'<') {
            int angles = 0;
            for (; i < first.size(); ++i) {
                angles += first.at(i) == u'<' ? 1 : first.at(i) == u'>' ? -1 : 0;
                if (angles == 0) {
                    ++i;
                    break;
                }
            }
            while (i < first.size() && first.at(i).isSpace()) {
                ++i;
            }
        }
        if (i < first.size() && first.at(i) == u'(') {
            open = i;
            start = at;
        }
    }
    if (open < 0) {
        return {};
    }
    // To the `)` that closes it, quotes skipped over.
    QString text;
    int depth = 0;
    QChar quote;
    for (int n = 0; n < MaxSignatureLines && line - 1 + n < lines.size(); ++n) {
        const QString piece = n == 0 ? first.sliced(start) : withoutComment(lines.at(line - 1 + n), comment).toString();
        const qsizetype from = n == 0 ? open - start : 0;
        for (qsizetype i = 0; i < piece.size(); ++i) {
            const QChar c = piece.at(i);
            text += c;
            if (i < from) {
                continue;
            }
            if (!quote.isNull()) {
                if (c == u'\\') {
                    if (i + 1 < piece.size()) {
                        text += piece.at(++i);
                    }
                } else if (c == quote) {
                    quote = QChar();
                }
            } else if (c == u'"' || c == u'\'') {
                quote = c;
            } else if (c == u'(') {
                ++depth;
            } else if (c == u')' && --depth == 0) {
                return text.simplified();
            }
        }
        text += u' ';
        quote = QChar(); // a quote left open doesn't run on
    }
    return {};
}

// The definition `id` as the map tells it. `lines` is its file's text by
// line, for the signature.
CodeMap::Definition told(const CodeMap::Data &d, int id, const QList<QStringView> &lines)
{
    const Def &def = d.defs.at(id);
    const FileEntry &file = d.files.at(def.file);
    CodeMap::Definition out;
    out.rel = file.rel;
    out.line = def.line;
    out.keyword = def.keyword;
    out.name = def.name;
    out.reachedBy = def.reachedBy;
    out.function = def.isFunction();
    out.fileLocal = def.fileLocal;
    out.owners = def.owners;
    if (out.function) {
        out.signature = signatureOf(lines, file.comment, def.line, def.name);
    }
    return out;
}

}

QList<CodeMap::Definition> CodeMap::definitions() const
{
    QList<Definition> list;
    if (d) {
        for (const FileEntry &file : d->files) {
            if (file.defsBegin == file.defsEnd) {
                continue;
            }
            const QList<QStringView> lines = linesOf(file.text);
            for (int id = file.defsBegin; id < file.defsEnd; ++id) {
                list.append(told(*d, id, lines));
            }
        }
    }
    return list;
}

QList<CodeMap::Definition> CodeMap::possiblyUnused() const
{
    QList<Definition> list;
    if (d) {
        for (const int id : d->suspects()) {
            list.append(told(*d, id, linesOf(d->files.at(d->defs.at(id).file).text)));
        }
    }
    return list;
}

QStringList CodeMap::files() const
{
    QStringList list;
    if (d) {
        for (const FileEntry &file : d->files) {
            list.append(file.rel);
        }
    }
    return list;
}

QString CodeMap::text(const QString &rel) const
{
    if (!d) {
        return {};
    }
    const auto found = d->byPath.constFind(rel);
    return found == d->byPath.constEnd() ? QString() : d->files.at(*found).text;
}

QStringList CodeMap::docs() const
{
    QStringList list;
    if (d) {
        for (const auto &[rel, text] : d->docs) {
            list.append(rel);
        }
    }
    return list;
}

QString CodeMap::docText(const QString &rel) const
{
    if (d) {
        for (const auto &[path, text] : d->docs) {
            if (path == rel) {
                return text;
            }
        }
    }
    return {};
}

int CodeMap::usedByFiles(const QString &rel) const
{
    if (!d) {
        return 0;
    }
    const std::optional<FileReport> report = d->fileReport(rel);
    return report ? int(report->usedBy.size()) : 0;
}

QList<CodeMap::Written> CodeMap::writtenAt(const QString &name) const
{
    QList<Written> found;
    if (!d || name.isEmpty()) {
        return found;
    }
    for (qsizetype f = 0; f < d->files.size(); ++f) {
        const FileEntry &file = d->files.at(f);
        if (file.comment.isEmpty() || !file.text.contains(name)) {
            continue;
        }
        // A definition's own name is passed over, once, as countWords does.
        QSet<int> defining = d->definingLines(int(f), name);
        const QList<QStringView> lines = linesOf(file.text);
        const qsizetype firstHere = found.size();
        eachWord(file.text, file.comment, file.language, file.types, [&](QStringView word, int line, bool dotted, Follow follow, QStringView qualifier) {
            if (word != name || defining.remove(line) || file.listsNamesAt(line)) {
                return;
            }
            // A declaration reads like a call, as blast_radius wants it.
            const bool call = follow == Follow::Call || follow == Follow::Declared;
            const bool declares = follow == Follow::Declared;
            const bool named = follow == Follow::Named;
            if (found.size() > firstHere && found.last().line == line) {
                // Each line once; a call there makes it a call, and a use in
                // code makes it more than named.
                found.last().named = found.last().named && named;
                if (call && !found.last().call) {
                    found.last().call = true;
                    found.last().declares = declares;
                    found.last().dotted = dotted;
                    found.last().qualifier = qualifier.toString();
                }
                return;
            }
            Written place;
            place.rel = file.rel;
            place.line = line;
            place.call = call;
            place.declares = declares;
            place.named = named;
            place.dotted = dotted;
            place.qualifier = qualifier.toString();
            place.code = line >= 1 && line <= lines.size() ? lines.at(line - 1).toString() : QString();
            const int in = d->functionAt(int(f), lines, line);
            place.inside = in >= 0 ? d->defs.at(in).name : QString();
            found.append(place);
        });
    }
    return found;
}

QList<CodeMap::Import> CodeMap::importsOf(const QString &rel) const
{
    QList<Import> list;
    if (!d) {
        return list;
    }
    const auto found = d->byPath.constFind(rel);
    if (found == d->byPath.constEnd()) {
        return list;
    }
    const FileEntry &file = d->files.at(*found);
    const auto add = [&](const Imports::Import &import) {
        if (import.optional && !import.target) {
            return; // a guess that led nowhere
        }
        list.append({import.source, import.line, import.target ? d->files.at(*import.target).rel : QString()});
    };
    if (file.module) {
        for (const Imports::Import &import : file.module->imports) {
            add(import);
        }
    }
    for (const Imports::Import &import : file.named) {
        add(import);
    }
    return list;
}

QStringList CodeMap::notImported() const
{
    QStringList list;
    if (d) {
        for (const int f : d->notImported()) {
            list.append(d->files.at(f).rel);
        }
    }
    return list;
}

// ---- For the tests (codemap_p.h) ---------------------------------------

#include "codemap_p.h"

bool CodeMapText::isMinified(const QString &rel, const QString &text)
{
    return ::isMinified(rel, text);
}

bool CodeMapText::callsByAnnotation(QStringView line)
{
    return ::callsByAnnotation(line);
}

QString CodeMapText::pascalCase(const QString &snake)
{
    return ::pascalCase(snake);
}

QString CodeMapText::implType(QStringView header)
{
    return ::implType(header);
}

QString CodeMapText::withoutComment(QStringView line, const QString &marker)
{
    return ::withoutComment(line, marker).toString();
}
