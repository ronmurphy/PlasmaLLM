// blast_radius: see blast.h and docs/blast-radius.md.

#include "blast.h"

#include "builtins.h"
#include "runtime.h"

#include <QDir>
#include <QHash>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <optional>

using namespace Qt::StringLiterals;

namespace Blast
{

namespace
{

const QString ByName = u"by name"_s;

// ---- Languages, by extension -----------------------------------------------

QString extensionOf(const QString &rel)
{
    const qsizetype slash = rel.lastIndexOf(u'/');
    const qsizetype dot = rel.lastIndexOf(u'.');
    return dot > slash + 1 ? rel.mid(dot + 1).toLower() : QString();
}

// The language of a file the map reads, for "what was checked": "GDScript",
// "Godot scenes", ".zig" for one not named here.
QString languageName(const QString &rel)
{
    if (rel == u"CMakeLists.txt"_s || rel.endsWith(u"/CMakeLists.txt"_s)) {
        return u"CMake"_s;
    }
    static const QHash<QString, QString> names{
        {u"c"_s, u"C/C++"_s},        {u"h"_s, u"C/C++"_s},          {u"cc"_s, u"C/C++"_s},          {u"cpp"_s, u"C/C++"_s},
        {u"cxx"_s, u"C/C++"_s},      {u"hpp"_s, u"C/C++"_s},        {u"hh"_s, u"C/C++"_s},          {u"hxx"_s, u"C/C++"_s},
        {u"rs"_s, u"Rust"_s},        {u"py"_s, u"Python"_s},        {u"gd"_s, u"GDScript"_s},       {u"js"_s, u"JavaScript"_s},
        {u"mjs"_s, u"JavaScript"_s}, {u"cjs"_s, u"JavaScript"_s},   {u"jsx"_s, u"JavaScript"_s},    {u"ts"_s, u"TypeScript"_s},
        {u"tsx"_s, u"TypeScript"_s}, {u"go"_s, u"Go"_s},            {u"sh"_s, u"shell"_s},          {u"bash"_s, u"shell"_s},
        {u"cs"_s, u"C#"_s},          {u"java"_s, u"Java"_s},        {u"kt"_s, u"Kotlin"_s},         {u"kts"_s, u"Kotlin"_s},
        {u"swift"_s, u"Swift"_s},    {u"php"_s, u"PHP"_s},          {u"rb"_s, u"Ruby"_s},           {u"lua"_s, u"Lua"_s},
        {u"vb"_s, u"Visual Basic"_s}, {u"bas"_s, u"Visual Basic"_s}, {u"cls"_s, u"Visual Basic"_s}, {u"frm"_s, u"Visual Basic"_s},
        {u"qml"_s, u"QML"_s},        {u"tscn"_s, u"Godot scenes"_s}, {u"tres"_s, u"Godot resources"_s}, {u"godot"_s, u"project.godot"_s},
        {u"html"_s, u"web pages"_s}, {u"htm"_s, u"web pages"_s},    {u"xml"_s, u"XML"_s},           {u"vue"_s, u"Vue"_s},
        {u"svelte"_s, u"Svelte"_s},  {u"xaml"_s, u"XAML"_s},        {u"cshtml"_s, u"Razor"_s},      {u"razor"_s, u"Razor"_s},
        {u"vbhtml"_s, u"Razor"_s},   {u"aspx"_s, u"ASP.NET"_s},     {u"jsp"_s, u"JSP"_s},           {u"erb"_s, u"ERB"_s},
    };
    const QString extension = extensionOf(rel);
    return names.value(extension, extension.isEmpty() ? u"no extension"_s : QString(u'.' + extension));
}

bool isCFamily(const QString &rel)
{
    static const QSet<QString> c{u"c"_s, u"h"_s, u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s, u"hxx"_s};
    return c.contains(extensionOf(rel));
}

bool isPython(const QString &rel)
{
    return extensionOf(rel) == u"py"_s;
}

bool isRust(const QString &rel)
{
    return extensionOf(rel) == u"rs"_s;
}

// The Rust module a file is: `bottom` for src/bottom.rs, `ui` for
// src/ui/mod.rs; empty for a crate's root (lib.rs, main.rs).
QString rustModuleOf(const QString &rel)
{
    const QString file = rel.sliced(rel.lastIndexOf(u'/') + 1);
    if (file == u"lib.rs"_s || file == u"main.rs"_s) {
        return {};
    }
    if (file == u"mod.rs"_s) {
        const QString folder = rel.left(rel.lastIndexOf(u'/'));
        return folder.sliced(folder.lastIndexOf(u'/') + 1);
    }
    return file.left(file.size() - 3);
}

// A Godot script, scene, resource or project.godot: the files whose paths
// Godot loads as it runs.
bool isGodot(const QString &rel)
{
    static const QSet<QString> godot{u"gd"_s, u"tscn"_s, u"tres"_s, u"godot"_s};
    return godot.contains(extensionOf(rel));
}

// Languages where a function that belongs to no type is never called after
// a `.`: there, `x.load()` is some type's load, not a removed free `load`.
bool noDottedFreeCalls(const QString &rel)
{
    static const QSet<QString> langs{u"c"_s, u"h"_s, u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s, u"hxx"_s, u"rs"_s, u"java"_s, u"cs"_s};
    return langs.contains(extensionOf(rel));
}

// Generics are written in angle brackets in these, so a `,` inside `<…>`
// doesn't part two parameters.
// Whether `'` quotes a single character in the language of `rel`, not a
// string.
bool quotesChars(const QString &rel)
{
    static const QSet<QString> langs{u"c"_s,  u"h"_s,    u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s, u"hxx"_s,
                                     u"rs"_s, u"java"_s, u"cs"_s, u"kt"_s,  u"kts"_s, u"go"_s,  u"m"_s,  u"mm"_s};
    return langs.contains(extensionOf(rel));
}

bool anglesNest(const QString &rel)
{
    static const QSet<QString> langs{u"c"_s,  u"h"_s,    u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s,  u"hxx"_s,
                                     u"rs"_s, u"java"_s, u"cs"_s, u"kt"_s,  u"kts"_s, u"ts"_s,  u"tsx"_s, u"mts"_s, u"cts"_s};
    return langs.contains(extensionOf(rel));
}

// The family of languages a file is in: a name defined in one is used
// from files of the same family (and QML from C++'s, see stillUses). A QML
// component's name in a C++ test's string isn't a use of it. JavaScript and
// QML are one, since QML calls the functions of the JavaScript files it
// imports; so are Kotlin and Java.
QString familyOf(const QString &rel)
{
    static const QHash<QString, QString> families{
        {u"c"_s, u"c"_s},     {u"h"_s, u"c"_s},     {u"cc"_s, u"c"_s},   {u"cpp"_s, u"c"_s},  {u"cxx"_s, u"c"_s},  {u"hpp"_s, u"c"_s},
        {u"hh"_s, u"c"_s},    {u"hxx"_s, u"c"_s},   {u"m"_s, u"c"_s},    {u"mm"_s, u"c"_s},   {u"js"_s, u"js"_s},  {u"mjs"_s, u"js"_s},
        {u"cjs"_s, u"js"_s},  {u"jsx"_s, u"js"_s},  {u"ts"_s, u"js"_s},  {u"tsx"_s, u"js"_s}, {u"mts"_s, u"js"_s}, {u"cts"_s, u"js"_s},
        {u"vue"_s, u"js"_s},  {u"svelte"_s, u"js"_s}, {u"qml"_s, u"js"_s}, {u"kt"_s, u"jvm"_s}, {u"kts"_s, u"jvm"_s}, {u"java"_s, u"jvm"_s},
    };
    const QString ext = extensionOf(rel);
    return families.value(ext, ext);
}

// Whether a name defined in the family `a` may be what a file of the
// family `b` means by it: the same family, or C++ and QML (JavaScript's),
// since QML uses what C++ hands it.
bool reaches(const QString &a, const QString &b)
{
    return a == b || (a == u"c"_s && b == u"js"_s) || (a == u"js"_s && b == u"c"_s);
}

// A QML component's property or signal: another file reaches it only
// through an object of that component (Runtime::qmlUses).
bool isQmlMember(const CodeMap::Definition &def)
{
    return def.rel.endsWith(u".qml"_s) && (def.keyword == u"property"_s || def.keyword == u"signal"_s);
}

// Whether `def` is a C++ class's Q_PROPERTY, which the code map lists (its
// cppMembers). QML uses it through an object of the class, as
// qtMembersQmlUses checks; in C++ the bare word is a parameter or a
// variable (`setReplaying(bool replaying)`), and never stands in for a
// function of that name.
bool isQtProperty(const CodeMap::Definition &def)
{
    return def.keyword == u"Q_PROPERTY"_s;
}

// The component a QML member belongs to: its inline component, else the
// file's ("BlastCard" for ui/BlastCard.qml).
QString componentOf(const CodeMap::Definition &def)
{
    if (!def.owners.isEmpty()) {
        return def.owners.first();
    }
    const QString file = def.rel.sliced(def.rel.lastIndexOf(u'/') + 1);
    return file.left(file.indexOf(u'.'));
}

// Why a C++ class's or a QML component's property or signal that's gone
// still matters where QML uses it.
QString memberReason(const Runtime::QtMember &m, const QString &rel, const QString &renamedTo, bool fileDeleted)
{
    if (m.signal) {
        const QString handler = Runtime::handlerOf(m.name);
        if (!renamedTo.isEmpty()) {
            return u"the signal %1() of %2 was renamed to %3() in %4; QML still handles %5 here"_s.arg(m.name, m.owner, renamedTo, rel, handler);
        }
        if (fileDeleted) {
            return u"the signal %1() of %2 was in %3, which was deleted; QML still handles it here as %4"_s.arg(m.name, m.owner, rel, handler);
        }
        return u"the signal %1() of %2 was removed from %3; QML still handles it here as %4"_s.arg(m.name, m.owner, rel, handler);
    }
    if (!renamedTo.isEmpty()) {
        return u"the property %1 of %2 was renamed to %3 in %4; QML still uses %1 here"_s.arg(m.name, m.owner, renamedTo, rel);
    }
    if (fileDeleted) {
        return u"the property %1 of %2 was in %3, which was deleted; QML still uses it here"_s.arg(m.name, m.owner, rel);
    }
    return u"the property %1 of %2 was removed from %3; QML still uses it here"_s.arg(m.name, m.owner, rel);
}

bool isWordChar(QChar c)
{
    return c.isLetterOrNumber() || c == u'_';
}

// Whether `text` has `word` as a word of its own.
bool hasWord(const QString &text, const QString &word)
{
    for (qsizetype at = text.indexOf(word); at >= 0; at = text.indexOf(word, at + 1)) {
        const qsizetype end = at + word.size();
        if ((at == 0 || !isWordChar(text.at(at - 1))) && (end >= text.size() || !isWordChar(text.at(end)))) {
            return true;
        }
    }
    return false;
}

// The word written before `name` and `::` on `code` (`fmt` in
// `std::fmt::Result`), or empty if it's written plainly anywhere there. The
// code map gives a qualifier only when it's a type's name (capitalised).
QString pathBefore(const QString &code, const QString &name)
{
    QString first;
    for (qsizetype at = code.indexOf(name); at >= 0; at = code.indexOf(name, at + 1)) {
        const qsizetype end = at + name.size();
        if ((at > 0 && isWordChar(code.at(at - 1))) || (end < code.size() && isWordChar(code.at(end)))) {
            continue;
        }
        if (at < 2 || code.mid(at - 2, 2) != u"::"_s) {
            return {};
        }
        qsizetype w = at - 2;
        while (w > 0 && isWordChar(code.at(w - 1))) {
            --w;
        }
        if (first.isEmpty()) {
            first = code.mid(w, at - 2 - w);
        }
    }
    return first;
}

// Line `line` (1-based) of `text`, or empty.
QString lineOf(const QString &text, int line)
{
    qsizetype start = 0;
    for (int at = 1; at < line && start >= 0; ++at) {
        start = text.indexOf(u'\n', start);
        start = start < 0 ? -1 : start + 1;
    }
    if (line < 1 || start < 0) {
        return {};
    }
    const qsizetype end = text.indexOf(u'\n', start);
    return text.mid(start, end < 0 ? -1 : end - start);
}

// Lines `line` to `line + count - 1` of `text`, joined by spaces: a C++
// declaration written over several lines, read as one.
QString linesFrom(const QString &text, int line, int count)
{
    QStringList lines;
    for (int at = line; at < line + count; ++at) {
        lines.append(lineOf(text, at));
    }
    return lines.join(u' ');
}

QString plural(int count, const QString &one, const QString &many)
{
    return u"%1 %2"_s.arg(count).arg(count == 1 ? one : many);
}

// ---- Parameters and arguments ------------------------------------------------

// How `<` and `>` are read when splitting at commas.
enum class Angles {
    // Never brackets: Python's or GDScript's `a < b`.
    No,
    // Always, in a signature of a language with generics:
    // `fn f(m: HashMap<K, V>)`.
    Always,
    // Only when the `<` follows a word with no space, as a type's do, in a
    // call: `f(std::pair<int, int>(1, 2), a < b)`.
    AfterWord,
};

// `text` split at the commas outside brackets and quotes. The commas of a
// Rust closure's parameters (`|a, b| a + b`) and of a Python lambda's
// (`lambda a, b: a + b`) don't split it either. `charQuotes`: `'` quotes
// one character (C, C++, Rust, Java…), so one that doesn't (Rust's `'a`,
// C++'s `1'000`) quotes nothing. `balanced` (if given) is false when a
// bracket or a quote is left open at the end, a misreading.
QStringList splitTopLevel(QStringView text, Angles angles, bool charQuotes, bool *balanced = nullptr)
{
    const auto wordChar = [](QChar c) {
        return c.isLetterOrNumber() || c == u'_';
    };
    QStringList parts;
    QString part;
    QString open; // the brackets open, innermost last
    QChar quote;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            part += c;
            if (c == u'\\' && i + 1 < text.size()) {
                part += text.at(++i);
            } else if (c == quote) {
                quote = QChar();
            }
            continue;
        }
        const QChar before = i > 0 ? text.at(i - 1) : QChar();
        const QChar after = i + 1 < text.size() ? text.at(i + 1) : QChar();
        if (c == u'\'' && charQuotes && after != u'\\' && (i + 2 >= text.size() || text.at(i + 2) != u'\'')) {
            // A lifetime or a digit separator: no quote.
        } else if (c == u'"' || c == u'\'') {
            quote = c;
        } else if (c == u'(' || c == u'[' || c == u'{') {
            open += c;
        } else if (c == u'<' && angles != Angles::No && after != u'=' && after != u'<' && before != u'<'
                   && (angles == Angles::Always || wordChar(before) || before == u':')) {
            open += c;
        } else if (c == u'>' && !open.isEmpty() && open.back() == u'<' && before != u'-' && before != u'=') {
            open.chop(1);
        } else if ((c == u')' || c == u']' || c == u'}') && !open.isEmpty()) {
            // A `<` left open inside is a comparison after all.
            while (!open.isEmpty() && open.back() == u'<') {
                open.chop(1);
            }
            open.chop(1);
        } else if (c == u'|' && open.isEmpty() && (part.trimmed().isEmpty() || part.trimmed() == u"move"_s)) {
            // A closure's parameters, to the `|` that closes them (`||`
            // for none).
            const qsizetype close = text.indexOf(u'|', i + 1);
            if (close > i) {
                part += text.mid(i, close - i + 1);
                i = close;
                continue;
            }
        } else if (c == u',' && open.isEmpty()) {
            const qsizetype lambda = part.lastIndexOf(u"lambda"_s);
            const bool inLambda = lambda >= 0 && (lambda == 0 || !wordChar(part.at(lambda - 1))) && part.size() > lambda + 6
                && !wordChar(part.at(lambda + 6)) && part.indexOf(u':', lambda) < 0;
            if (!inLambda) {
                parts.append(part.trimmed());
                part.clear();
                continue;
            }
        }
        part += c;
    }
    parts.append(part.trimmed());
    if (balanced) {
        *balanced = open.isEmpty() && quote.isNull();
    }
    // A trailing comma (Rust, Kotlin, Python, TypeScript) leaves an empty
    // last part; nothing at all is no parts.
    if (!parts.isEmpty() && parts.last().isEmpty()) {
        parts.removeLast();
    }
    return parts;
}

// Whether `part` has an `=` of its own: a default value or a named
// argument, not `==`, `<=`, `=>`.
qsizetype assignmentIn(const QString &part)
{
    int depth = 0;
    QChar quote;
    for (qsizetype i = 0; i < part.size(); ++i) {
        const QChar c = part.at(i);
        if (!quote.isNull()) {
            if (c == u'\\') {
                ++i;
            } else if (c == quote) {
                quote = QChar();
            }
            continue;
        }
        if (c == u'"' || c == u'\'') {
            quote = c;
        } else if (c == u'(' || c == u'[' || c == u'{') {
            ++depth;
        } else if (c == u')' || c == u']' || c == u'}') {
            --depth;
        } else if (c == u'=' && depth == 0) {
            const QChar before = i > 0 ? part.at(i - 1) : QChar();
            const QChar after = i + 1 < part.size() ? part.at(i + 1) : QChar();
            // (`:=` is GDScript's default with its type inferred.)
            if (after != u'=' && after != u'>' && before != u'=' && before != u'!' && before != u'<' && before != u'>') {
                return i;
            }
        }
    }
    return -1;
}

// The text inside the parentheses of `signature` (name, perhaps `<…>`, then
// `(…)`), or none.
std::optional<QStringView> insideParentheses(QStringView signature)
{
    int angles = 0;
    for (qsizetype i = 0; i < signature.size(); ++i) {
        const QChar c = signature.at(i);
        if (c == u'<') {
            ++angles;
        } else if (c == u'>' && angles > 0) {
            --angles;
        } else if (c == u'(' && angles == 0) {
            if (!signature.endsWith(u')') || signature.size() - i < 2) {
                return std::nullopt;
            }
            return signature.mid(i + 1, signature.size() - i - 2);
        }
    }
    return std::nullopt;
}

bool isSelf(const QString &part, const QString &rel, bool method, bool first)
{
    if (isRust(rel)) {
        QString p = part;
        p.remove(u' ');
        return p == u"self"_s || p == u"&self"_s || p == u"&mutself"_s || p == u"mutself"_s || p.startsWith(u"self:"_s) || p.startsWith(u"&'"_s);
    }
    if (isPython(rel) || extensionOf(rel) == u"gd"_s) {
        return method && first && (part == u"self"_s || part == u"cls"_s);
    }
    // TypeScript's `this: Foo` says what `this` is; it's no argument.
    return first && (part.startsWith(u"this:"_s) || part.startsWith(u"this :"_s));
}

// ---- Calls and declarations on a line --------------------------------------

// Each `name(` on `code` as a word of its own: where its `(` is.
QList<qsizetype> callsOn(const QString &code, const QString &name)
{
    QList<qsizetype> opens;
    for (qsizetype at = code.indexOf(name); at >= 0; at = code.indexOf(name, at + 1)) {
        const qsizetype end = at + name.size();
        if ((at > 0 && isWordChar(code.at(at - 1))) || (end < code.size() && isWordChar(code.at(end)))) {
            continue;
        }
        qsizetype i = end;
        while (i < code.size() && code.at(i).isSpace()) {
            ++i;
        }
        if (i < code.size() && code.at(i) == u'(') {
            opens.append(i);
        }
    }
    return opens;
}

// The text from the `(` at `open` to its `)` on the same line, or none.
std::optional<QString> argumentText(const QString &code, qsizetype open)
{
    int depth = 0;
    QChar quote;
    for (qsizetype i = open; i < code.size(); ++i) {
        const QChar c = code.at(i);
        if (!quote.isNull()) {
            if (c == u'\\') {
                ++i;
            } else if (c == quote) {
                quote = QChar();
            }
            continue;
        }
        if (c == u'"' || c == u'\'') {
            quote = c;
        } else if (c == u'(') {
            ++depth;
        } else if (c == u')' && --depth == 0) {
            return code.mid(open + 1, i - open - 1);
        }
    }
    return std::nullopt;
}

// ---- The report's lines ----------------------------------------------------

QString argumentsText(const Parameters &p)
{
    if (p.most < 0) {
        return u"at least "_s + plural(p.least, u"argument"_s, u"arguments"_s);
    }
    if (p.least == p.most) {
        return plural(p.most, u"argument"_s, u"arguments"_s);
    }
    return u"%1 to %2 arguments"_s.arg(p.least).arg(p.most);
}

bool fits(const Parameters &p, int count)
{
    return count >= p.least && (p.most < 0 || count <= p.most);
}

QStringList sortedList(const QSet<QString> &set)
{
    QStringList list(set.cbegin(), set.cend());
    list.sort();
    return list;
}

} // namespace

// ---- Findings --------------------------------------------------------------

QString Finding::key() const
{
    return QString(rel + u'\n' + name + u'\n' + reason);
}

QString Finding::text() const
{
    return u"%1 > %2 > %3 - %4 (%5)"_s.arg(rel, name, QString::number(line), reason, how.isEmpty() ? ByName : how);
}

QString Report::text() const
{
    const QString body = bodyText();
    return note.isEmpty() || body.isEmpty() ? body : QString(note + u'\n' + body);
}

QString Report::checked() const
{
    if (!error.isEmpty() || changed.isEmpty()) {
        return QString();
    }
    // The most first, then by name.
    QHash<QString, int> counts;
    for (const QString &rel : changed) {
        ++counts[languageName(rel)];
    }
    QList<std::pair<QString, int>> languages;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        languages.append({it.key(), it.value()});
    }
    std::sort(languages.begin(), languages.end(), [](const auto &a, const auto &b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    QStringList parts;
    for (const auto &[language, count] : std::as_const(languages)) {
        parts.append(u"%1 %2"_s.arg(language, QString::number(count)));
    }
    return u"Checked by name: %1 (%2)."_s.arg(plural(int(changed.size()), u"changed file"_s, u"changed files"_s), parts.join(u", "_s));
}

QString Report::bodyText() const
{
    if (!error.isEmpty()) {
        return error;
    }
    if (changed.isEmpty()) {
        return since.isEmpty() ? QString() : u"No code changed since %1."_s.arg(since);
    }
    if (findings.isEmpty()) {
        return since.isEmpty() ? u"No issues found for blast radius"_s : u"No issues found for blast radius since %1"_s.arg(since);
    }
    QStringList lines{since.isEmpty() ? u"blast radius has found:"_s : u"blast radius has found, since %1:"_s.arg(since)};
    for (const Finding &finding : findings) {
        lines.append(finding.text());
    }
    if (more > 0) {
        // "(and 412 more: update_view 410, dismiss 2)"
        QStringList names;
        for (qsizetype i = 0; i < moreOf.size() && i < 5; ++i) {
            names.append(u"%1 %2"_s.arg(moreOf.at(i).first).arg(moreOf.at(i).second));
        }
        if (moreOf.size() > 5) {
            names.append(u"…"_s);
        }
        lines.append(u"(and %1 more: %2)"_s.arg(QString::number(more), names.join(u", "_s)));
    }
    if (cleared > 0) {
        // "(rust-analyzer showed 2 more were fine.)"
        QString servers = clearedBy.join(u", "_s);
        if (clearedBy.size() > 1) {
            const qsizetype last = servers.lastIndexOf(u", "_s);
            servers = QString(servers.left(last) + u" and "_s + servers.mid(last + 2));
        }
        lines.append(u"(%1 showed %2 more %3 fine.)"_s.arg(servers, QString::number(cleared), cleared == 1 ? u"was"_s : u"were"_s));
    }
    QString last = u"Changed: "_s + plural(int(changed.size()), u"file"_s, u"files"_s) + u'.';
    if (mostUsedBy > 0) {
        last += u" The most used of them: %1 (used by %2)."_s.arg(mostUsed, plural(mostUsedBy, u"file"_s, u"files"_s));
    }
    lines.append(last);
    return lines.join(u'\n');
}

// ---- The pieces --------------------------------------------------------------

bool countsArguments(const QString &rel)
{
    static const QSet<QString> langs{u"c"_s,  u"h"_s,  u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s,  u"hxx"_s, u"rs"_s,  u"go"_s,
                                     u"py"_s, u"kt"_s, u"kts"_s, u"java"_s, u"cs"_s, u"gd"_s,  u"ts"_s,  u"tsx"_s, u"mts"_s, u"cts"_s};
    return langs.contains(extensionOf(rel));
}

Parameters parametersOf(const QString &signature, const QString &rel, bool method)
{
    Parameters p;
    const std::optional<QStringView> inside = insideParentheses(signature);
    if (!inside) {
        return p;
    }
    const QStringList parts = splitTopLevel(*inside, anglesNest(rel) ? Angles::Always : Angles::No, quotesChars(rel));
    p.most = 0;
    for (qsizetype n = 0; n < parts.size(); ++n) {
        const QString &part = parts.at(n);
        if (isSelf(part, rel, method, n == 0)) {
            continue;
        }
        if (isCFamily(rel) && parts.size() == 1 && part == u"void"_s) {
            break; // `f(void)`: none
        }
        // Python's markers: `/` ends the positional-only ones; a bare `*`
        // makes what follows named-only, which a count can't check.
        if (isPython(rel) && part == u"/"_s) {
            continue;
        }
        if (isPython(rel) && part == u"*"_s) {
            return Parameters();
        }
        const bool many = part.contains(u"..."_s) || part.startsWith(u'*') || part.startsWith(u"vararg "_s) || part.startsWith(u"params "_s);
        if (many) {
            p.most = -1;
            continue;
        }
        // A default value (`tries = 3`), or TypeScript's `tries?: number`.
        const qsizetype colon = part.indexOf(u':');
        const bool optional = assignmentIn(part) >= 0 || (colon > 0 && part.at(colon - 1) == u'?');
        if (p.most >= 0) {
            ++p.most;
        }
        if (!optional) {
            ++p.least;
        }
    }
    p.known = true;
    return p;
}

QList<int> argumentsAt(const QString &code, const QString &name, const QString &rel)
{
    QList<int> counts;
    for (const qsizetype open : callsOn(code, name)) {
        const std::optional<QString> text = argumentText(code, open);
        if (!text) {
            counts.append(-1);
            continue;
        }
        if (text->trimmed().isEmpty()) {
            counts.append(0);
            continue;
        }
        bool balanced = true;
        const QStringList parts = splitTopLevel(*text, Angles::AfterWord, quotesChars(rel), &balanced);
        bool clear = balanced;
        for (const QString &part : parts) {
            // Named (`tries=3`, `tries = 3`, C#'s `tries: 3`) or spread
            // (`*args`, `...rest`) arguments: how many parameters they fill
            // isn't known from here.
            const bool named = assignmentIn(part) >= 0 && isWordChar(part.at(0));
            if (named || part.startsWith(u'*') || part.startsWith(u"..."_s)) {
                clear = false;
            }
        }
        counts.append(clear ? int(parts.size()) : -1);
    }
    return counts;
}

// ---- The check ---------------------------------------------------------------

namespace
{

using Definition = CodeMap::Definition;

// What the check works from: the two maps and how they differ.
struct Turn {
    const CodeMap &before;
    const CodeMap &after;
    QSet<QString> changed; // in both, with other text
    QSet<QString> added;
    QSet<QString> deleted;
    QList<Definition> beforeDefs;
    QList<Definition> afterDefs;
    QHash<QString, QList<int>> beforeNamed; // name -> places in beforeDefs
    QHash<QString, QList<int>> afterNamed;
    QList<Finding> found;

    Turn(const CodeMap &b, const CodeMap &a)
        : before(b)
        , after(a)
    {
    }

    // Read once, when a GDScript function or signal is gone.
    std::optional<Runtime::SceneConnections> scenes;

    void add(Finding::Kind kind, const QString &rel, const QString &name, int line, const QString &reason, const QString &definedIn = {}, int definedLine = 0)
    {
        Finding finding;
        finding.kind = kind;
        finding.rel = rel;
        finding.name = name;
        finding.line = line;
        finding.reason = reason;
        finding.how = ByName;
        finding.definedIn = definedIn;
        finding.definedLine = definedLine;
        found.append(finding);
    }
    // One only a run shows (Finding::atRunTime).
    void addAtRunTime(const QString &rel, const QString &name, int line, const QString &reason, const QString &definedIn, int definedLine)
    {
        add(Finding::Kind::StillUsed, rel, name, line, reason, definedIn, definedLine);
        found.last().atRunTime = true;
    }

    void readFiles();
    void readDefinitions();
    bool stillDefined(const Definition &def) const;
    QHash<QString, QString> renames() const;
    bool stillUses(const Definition &def, const CodeMap::Written &place) const;
    void removedButUsed();
    void godotLooksUp(const Definition &def, const QString &renamedTo, const QList<CodeMap::Written> &written);
    void qtMembersQmlUses();
    void callsThatNoLongerFit();
    void importsOfGoneFiles();
    void docsStillNaming();

    // What removedButUsed found gone, for docsStillNaming: places in
    // beforeDefs, in name order, and the renamed ones' new names.
    QList<int> removedDefs;
    QHash<QString, QString> renamedTo;
};

void Turn::readFiles()
{
    const QStringList was = before.files();
    const QStringList now = after.files();
    const QSet<QString> nowSet(now.cbegin(), now.cend());
    const QSet<QString> wasSet(was.cbegin(), was.cend());
    for (const QString &rel : was) {
        if (!nowSet.contains(rel)) {
            deleted.insert(rel);
        } else if (before.text(rel) != after.text(rel)) {
            changed.insert(rel);
        }
    }
    for (const QString &rel : now) {
        if (!wasSet.contains(rel)) {
            added.insert(rel);
        }
    }
}

void Turn::readDefinitions()
{
    beforeDefs = before.definitions();
    afterDefs = after.definitions();
    for (qsizetype i = 0; i < beforeDefs.size(); ++i) {
        beforeNamed[beforeDefs.at(i).name].append(int(i));
    }
    for (qsizetype i = 0; i < afterDefs.size(); ++i) {
        afterNamed[afterDefs.at(i).name].append(int(i));
    }
}

// The definitions renamed in a changed file: old name -> new name. One
// removed where one new one of the same kind now stands, between the same
// two neighbours that stayed.
QHash<QString, QString> Turn::renames() const
{
    QHash<QString, QString> renamed;
    QHash<QString, QList<int>> wasIn;
    QHash<QString, QList<int>> nowIn;
    for (qsizetype i = 0; i < beforeDefs.size(); ++i) {
        if (changed.contains(beforeDefs.at(i).rel)) {
            wasIn[beforeDefs.at(i).rel].append(int(i));
        }
    }
    for (qsizetype i = 0; i < afterDefs.size(); ++i) {
        if (changed.contains(afterDefs.at(i).rel)) {
            nowIn[afterDefs.at(i).rel].append(int(i));
        }
    }
    for (auto file = wasIn.cbegin(); file != wasIn.cend(); ++file) {
        const QList<int> &was = file.value();
        const QList<int> now = nowIn.value(file.key());
        QSet<QString> nowNames;
        for (const int i : now) {
            nowNames.insert(afterDefs.at(i).name);
        }
        // The definitions that stayed (in this file), as stepping stones.
        const auto stayed = [&](int beforeIndex) {
            return nowNames.contains(beforeDefs.at(beforeIndex).name);
        };
        const auto positionNow = [&](const QString &name) {
            for (qsizetype n = 0; n < now.size(); ++n) {
                if (afterDefs.at(now.at(n)).name == name) {
                    return n;
                }
            }
            return qsizetype(-1);
        };
        qsizetype w = 0;
        while (w < was.size()) {
            if (stayed(was.at(w))) {
                ++w;
                continue;
            }
            // A run of removed ones, between two that stayed (or an end).
            const qsizetype runStart = w;
            while (w < was.size() && !stayed(was.at(w))) {
                ++w;
            }
            if (w - runStart != 1) {
                continue; // several gone at once: which became which isn't clear
            }
            const Definition &gone = beforeDefs.at(was.at(runStart));
            if (stillDefined(gone)) {
                continue; // still defined somewhere: moved, not renamed
            }
            const qsizetype from = runStart > 0 ? positionNow(beforeDefs.at(was.at(runStart - 1)).name) + 1 : 0;
            const qsizetype to = w < was.size() ? positionNow(beforeDefs.at(was.at(w)).name) : now.size();
            QStringList fresh;
            for (qsizetype n = from; n >= 0 && n < to && n < now.size(); ++n) {
                const Definition &d = afterDefs.at(now.at(n));
                if (!beforeNamed.contains(d.name) && d.keyword == gone.keyword && d.function == gone.function) {
                    fresh.append(d.name);
                }
            }
            if (fresh.size() == 1) {
                renamed.insert(gone.name, fresh.first());
            }
        }
    }
    return renamed;
}

// Whether `def`'s name is still defined where its uses may mean it: in a
// family of languages that reaches its own (a C++ `told()` is no QML
// component's `told`), and for a QML component's property or signal, in
// that component.
bool Turn::stillDefined(const Definition &def) const
{
    const QString family = familyOf(def.rel);
    for (const int i : afterNamed.value(def.name)) {
        const Definition &now = afterDefs.at(i);
        if (def.function && isQtProperty(now)) {
            continue; // `Q_PROPERTY(QString title READ title)` without title()
        }
        if (isQmlMember(def) ? (now.rel == def.rel && componentOf(now) == componentOf(def)) : reaches(familyOf(now.rel), family)) {
            return true;
        }
    }
    return false;
}

// Whether `place` is a use of the removed `def`, as far as names can tell.
bool Turn::stillUses(const Definition &def, const CodeMap::Written &place) const
{
    if (def.fileLocal && place.rel != def.rel) {
        return false;
    }
    // Within its family of languages; and QML uses what C++ hands it
    // (types, properties, Q_INVOKABLE methods), but not the other way.
    const QString family = familyOf(def.rel);
    if (familyOf(place.rel) != family && !(family == u"c"_s && place.rel.endsWith(u".qml"_s))) {
        return false;
    }
    if (def.function && !place.call) {
        return false; // named, not called: a variable or a word that happens to match
    }
    if (place.named) {
        return false; // only in a string ("AMBER"): a key or a label as often as a use
    }
    const QString qualifier = place.qualifier.isEmpty() ? pathBefore(place.code, def.name) : place.qualifier;
    if (isRust(def.rel) && place.rel != def.rel && qualifier.isEmpty() && !place.dotted) {
        // Another module's item comes in by a `use` naming its module (`use
        // crate::bottom::Tab`). A glob of another enum's (`use egui::Key::*`,
        // then `Tab =>`) is not it.
        // As a path (`bottom::Tab`) or in a `use` line, not a comment's word
        // ("the bottom panel").
        const QString module = rustModuleOf(def.rel);
        if (!module.isEmpty()) {
            const QString escaped = QRegularExpression::escape(module);
            const QRegularExpression named(u"\\b%1\\s*::|^\\s*(?:pub(?:\\([^)]*\\))?\\s+)?use\\b[^;]*\\b%1\\b"_s.arg(escaped),
                                           QRegularExpression::MultilineOption);
            if (!named.match(after.text(place.rel)).hasMatch()) {
                return false;
            }
        }
    }
    if (!qualifier.isEmpty()) {
        if (!def.owners.isEmpty()) {
            if (!def.owners.contains(qualifier)) {
                return false; // another type's: `QFile::exists` for a removed `Store::exists`
            }
        } else {
            // Through its module or namespace: `gitwatch::take` for take() in
            // gitwatch.rs, `LineDiff::Result` for a struct in `namespace
            // LineDiff`. Some other `::Result` (`std::fmt::Result`) is not it.
            const QString file = def.rel.sliced(def.rel.lastIndexOf(u'/') + 1);
            // A Rust mod.rs is its folder's module (`ui::Pane`).
            const QString stem = file == u"mod.rs"_s ? rustModuleOf(def.rel) : file.left(file.indexOf(u'.'));
            if (qualifier != stem && !hasWord(before.text(def.rel), qualifier)) {
                return false;
            }
        }
    }
    if (place.dotted) {
        if (!Builtins::sharedWith(def.rel, def.name).isEmpty()) {
            return false; // the language's own method: `items.size()`
        }
        if (def.owners.isEmpty()) {
            if (noDottedFreeCalls(place.rel)) {
                return false;
            }
        } else {
            // As the code map counts a method's uses: only in a file that
            // names its type.
            const QString text = after.text(place.rel);
            bool named = false;
            for (const QString &owner : def.owners) {
                named = named || hasWord(text, owner);
            }
            if (!named) {
                return false;
            }
        }
    }
    return true;
}

void Turn::removedButUsed()
{
    const QHash<QString, QString> renamed = renames();
    // Each name once, in file and line order.
    QMap<QString, int> removed;
    for (qsizetype i = 0; i < beforeDefs.size(); ++i) {
        const Definition &def = beforeDefs.at(i);
        if (isQtProperty(def)) {
            continue; // qtMembersQmlUses
        }
        if ((changed.contains(def.rel) || deleted.contains(def.rel)) && !stillDefined(def) && !removed.contains(def.name)) {
            removed.insert(def.name, int(i));
        }
    }
    removedDefs = removed.values();
    renamedTo = renamed;
    for (auto it = removed.cbegin(); it != removed.cend(); ++it) {
        const Definition &def = beforeDefs.at(it.value());
        const QString shown = def.function ? QString(def.name + u"()"_s) : def.name;
        QString reason;
        if (renamed.contains(def.name)) {
            reason = u"%1 was renamed to %2 in %3; this still says %4"_s.arg(shown, renamed.value(def.name), def.rel, def.name);
        } else if (deleted.contains(def.rel)) {
            reason = u"%1 was in %2, which was deleted"_s.arg(shown, def.rel);
        } else {
            reason = u"%1 was removed from %2; still %3 here"_s.arg(shown, def.rel, def.function ? u"called"_s : u"used"_s);
        }
        const bool qmlMember = isQmlMember(def);
        const QList<CodeMap::Written> written = after.writtenAt(def.name);
        for (const CodeMap::Written &place : written) {
            if (qmlMember && place.rel != def.rel) {
                continue; // through an object of the component, below
            }
            if (stillUses(def, place)) {
                add(Finding::Kind::StillUsed, place.rel, def.name, place.line, reason, def.rel, def.line);
            }
        }
        if (extensionOf(def.rel) == u"gd"_s && (def.function || def.keyword == u"signal"_s)) {
            godotLooksUp(def, renamed.value(def.name), written);
        }
        // A deleted component's own uses (`BlastCard {`) are found as a
        // type's; its members' then say nothing more.
        if (qmlMember && !deleted.contains(def.rel)) {
            const Runtime::QtMember member{def.name, componentOf(def), def.line, def.keyword == u"signal"_s};
            const QString why = memberReason(member, def.rel, renamed.value(def.name), false);
            for (const Runtime::Place &place : Runtime::qmlUses(after, member)) {
                if (place.rel != def.rel) {
                    addAtRunTime(place.rel, member.signal ? Runtime::handlerOf(def.name) : def.name, place.line, why, def.rel, def.line);
                }
            }
        }
    }
}

// A GDScript function or signal that's gone, where Godot is still given it:
// by name in a string or a scene (only a run shows it), or as a Callable.
void Turn::godotLooksUp(const Definition &def, const QString &renamedTo, const QList<CodeMap::Written> &written)
{
    if (!Builtins::sharedWith(def.rel, def.name).isEmpty()) {
        return; // Godot's own: `has_method("queue_free")`
    }
    const QString shown = def.function ? QString(def.name + u"()"_s) : def.name;
    QString lookedUp;
    QString handed;
    if (!renamedTo.isEmpty()) {
        lookedUp = u"%1 was renamed to %2 in %3; Godot still looks up %4 here"_s.arg(shown, renamedTo, def.rel, def.name);
        handed = u"%1 was renamed to %2 in %3; this still says %4"_s.arg(shown, renamedTo, def.rel, def.name);
    } else if (deleted.contains(def.rel)) {
        lookedUp = u"%1 was in %2, which was deleted; Godot still looks it up here"_s.arg(shown, def.rel);
        handed = u"%1 was in %2, which was deleted"_s.arg(shown, def.rel);
    } else {
        lookedUp = u"%1 was removed from %2; Godot still looks it up here"_s.arg(shown, def.rel);
        handed = u"%1 was removed from %2; still handed on here"_s.arg(shown, def.rel);
    }
    for (const CodeMap::Written &place : written) {
        if (extensionOf(place.rel) != u"gd"_s || !Runtime::godotHandsOn(place, def.name, def.function)) {
            continue;
        }
        if (place.named) {
            addAtRunTime(place.rel, def.name, place.line, lookedUp, def.rel, def.line);
        } else {
            // Code GDScript reads as it loads the script: a server can check it.
            add(Finding::Kind::StillUsed, place.rel, def.name, place.line, handed, def.rel, def.line);
        }
    }
    if (!scenes) {
        scenes = Runtime::sceneConnections(after);
    }
    for (const Runtime::Place &place : def.function ? scenes->methods.value(def.name) : scenes->signalNames.value(def.name)) {
        addAtRunTime(place.rel, def.name, place.line, lookedUp, def.rel, def.line);
    }
}

// A C++ class's Q_PROPERTY or signal that's gone, still used from QML: read
// from the changed files here (Runtime::qtMembersOf). The code map lists
// them too now, for its answers; removedButUsed finds a gone signal's C++
// emits by name, and leaves a Q_PROPERTY to this.
void Turn::qtMembersQmlUses()
{
    struct Gone {
        QString rel;
        Runtime::QtMember member;
        QString renamedTo;
    };
    const auto keyOf = [](const Runtime::QtMember &m) {
        return QString((m.signal ? u"signal "_s : u"property "_s) + m.owner + u' ' + m.name);
    };
    const auto kindOf = [](const Runtime::QtMember &m) {
        return QString((m.signal ? u"signal "_s : u"property "_s) + m.owner);
    };
    QList<Gone> gone;
    for (const QString &rel : sortedList(changed + deleted)) {
        if (!isCFamily(rel)) {
            continue;
        }
        const QList<Runtime::QtMember> was = Runtime::qtMembersOf(before.text(rel));
        if (was.isEmpty()) {
            continue;
        }
        const QList<Runtime::QtMember> now = deleted.contains(rel) ? QList<Runtime::QtMember>() : Runtime::qtMembersOf(after.text(rel));
        QSet<QString> wasKeys;
        QSet<QString> nowKeys;
        for (const Runtime::QtMember &m : was) {
            wasKeys.insert(keyOf(m));
        }
        for (const Runtime::QtMember &m : now) {
            nowKeys.insert(keyOf(m));
        }
        // By class and kind: one gone where one new one stands is renamed.
        QMap<QString, QList<Runtime::QtMember>> removedBy;
        QHash<QString, QList<Runtime::QtMember>> addedBy;
        for (const Runtime::QtMember &m : was) {
            if (!nowKeys.contains(keyOf(m))) {
                removedBy[kindOf(m)].append(m);
            }
        }
        for (const Runtime::QtMember &m : now) {
            if (!wasKeys.contains(keyOf(m))) {
                addedBy[kindOf(m)].append(m);
            }
        }
        for (auto it = removedBy.cbegin(); it != removedBy.cend(); ++it) {
            const QList<Runtime::QtMember> fresh = addedBy.value(it.key());
            for (const Runtime::QtMember &m : it.value()) {
                gone.append({rel, m, it.value().size() == 1 && fresh.size() == 1 ? fresh.first().name : QString()});
            }
        }
    }
    if (gone.isEmpty()) {
        return;
    }
    QHash<QString, QList<Runtime::QtMember>> membersNow; // by file, each read once
    const QStringList files = after.files();
    for (const Gone &g : std::as_const(gone)) {
        // Still one of that name somewhere (moved to another class or file):
        // QML may mean either.
        bool still = false;
        for (const QString &rel : files) {
            if (!isCFamily(rel) || !after.text(rel).contains(g.member.name)) {
                continue;
            }
            auto members = membersNow.find(rel);
            if (members == membersNow.end()) {
                members = membersNow.insert(rel, Runtime::qtMembersOf(after.text(rel)));
            }
            for (const Runtime::QtMember &m : std::as_const(*members)) {
                still = still || (m.name == g.member.name && m.signal == g.member.signal);
            }
            if (still) {
                break;
            }
        }
        if (still) {
            continue;
        }
        const Runtime::QtMember &m = g.member;
        const QString reason = memberReason(m, g.rel, g.renamedTo, deleted.contains(g.rel));
        const QString written = m.signal ? Runtime::handlerOf(m.name) : m.name;
        for (const Runtime::Place &place : Runtime::qmlUses(after, m)) {
            addAtRunTime(place.rel, written, place.line, reason, g.rel, m.line);
        }
    }
}

void Turn::callsThatNoLongerFit()
{
    for (const Definition &now : std::as_const(afterDefs)) {
        if (!now.function || !changed.contains(now.rel) || !countsArguments(now.rel)) {
            continue;
        }
        // Only a name defined once, before and after: with two, which one a
        // call means isn't known by name.
        const QList<int> wasNamed = beforeNamed.value(now.name);
        if (afterNamed.value(now.name).size() != 1 || wasNamed.size() != 1) {
            continue;
        }
        const Definition &was = beforeDefs.at(wasNamed.first());
        if (was.rel != now.rel || !was.function) {
            continue;
        }
        const bool method = !now.owners.isEmpty();
        Parameters newly = parametersOf(now.signature, now.rel, method);
        Parameters earlier = parametersOf(was.signature, was.rel, method);
        if (!newly.known || !earlier.known || (newly.least == earlier.least && newly.most == earlier.most)) {
            continue;
        }
        const QList<CodeMap::Written> places = after.writtenAt(now.name);
        // C and C++: the declarations, in headers and class bodies, where the
        // default values are written.
        QList<const CodeMap::Written *> calls;
        for (const CodeMap::Written &place : places) {
            if (!place.call) {
                continue;
            }
            if (isCFamily(place.rel) && place.inside.isEmpty() && place.declares) {
                QList<qsizetype> opens = callsOn(place.code, now.name);
                if (!opens.isEmpty()) {
                    std::optional<QString> inside = argumentText(place.code, opens.first());
                    if (!inside) {
                        // Written over several lines: its defaults may be
                        // on the later ones (up to 12 lines are read).
                        const QString joined = linesFrom(after.text(place.rel), place.line, 12);
                        opens = callsOn(joined, now.name);
                        if (!opens.isEmpty()) {
                            inside = argumentText(joined, opens.first());
                        }
                    }
                    if (!inside) {
                        continue;
                    }
                    const Parameters declared = parametersOf(QString(now.name + u'(' + *inside + u')'), place.rel, method);
                    if (!declared.known) {
                        continue;
                    }
                    if (declared.most != newly.most && newly.most >= 0 && declared.most >= 0) {
                        add(Finding::Kind::Declaration, place.rel, now.name, place.line,
                            u"%1() is declared here with %2, but defined with %3 in %4"_s.arg(now.name, plural(declared.most, u"parameter"_s, u"parameters"_s),
                                                                                              plural(newly.most, u"parameter"_s, u"parameters"_s), now.rel),
                            now.rel, now.line);
                    } else {
                        // Its defaults count: C++ writes them only there.
                        newly.least = std::min(newly.least, declared.least);
                        earlier.least = std::min(earlier.least, declared.least);
                    }
                    continue;
                }
            }
            calls.append(&place);
        }
        if (newly.least == earlier.least && newly.most == earlier.most) {
            continue;
        }
        for (const CodeMap::Written *place : std::as_const(calls)) {
            for (const int count : argumentsAt(place->code, now.name, place->rel)) {
                // Listed only if it fitted before: else it's misread, or was
                // wrong already.
                if (count >= 0 && !fits(newly, count) && fits(earlier, count)) {
                    add(Finding::Kind::Arguments, place->rel, now.name, place->line,
                        u"%1() takes %2 now; given %3"_s.arg(now.name, argumentsText(newly), QString::number(count)), now.rel, now.line);
                    break;
                }
            }
        }
    }
}

void Turn::importsOfGoneFiles()
{
    for (const QString &rel : after.files()) {
        QList<CodeMap::Import> nowhere;
        for (const CodeMap::Import &import : after.importsOf(rel)) {
            if (import.target.isEmpty()) {
                nowhere.append(import);
            }
        }
        if (nowhere.isEmpty()) {
            continue;
        }
        const QList<CodeMap::Import> was = before.importsOf(rel);
        for (const CodeMap::Import &import : std::as_const(nowhere)) {
            for (const CodeMap::Import &earlier : was) {
                if (earlier.source != import.source || earlier.target.isEmpty()) {
                    continue;
                }
                if (!deleted.contains(earlier.target)) {
                    break; // the file is there: it leads nowhere for another reason
                }
                // Moved: one new file with its name.
                const QString name = earlier.target.sliced(earlier.target.lastIndexOf(u'/') + 1);
                QStringList movedTo;
                for (const QString &fresh : added) {
                    if (fresh == name || fresh.endsWith(QString(u'/' + name))) {
                        movedTo.append(fresh);
                    }
                }
                const bool godot = isGodot(rel);
                if (godot && movedTo.size() == 1 && lineOf(after.text(rel), import.line).contains(u"uid=\"uid://"_s)) {
                    break; // Godot finds a moved file by its uid, when its .uid file moved with it
                }
                const bool buildList = rel == u"CMakeLists.txt"_s || rel.endsWith(u"/CMakeLists.txt"_s);
                const QString verb = godot ? u"loads"_s : buildList ? u"lists"_s : u"imports"_s;
                const QString reason = movedTo.size() == 1 ? u"%1 %2, which was moved to %3"_s.arg(verb, earlier.target, movedTo.first())
                                                           : u"%1 %2, which was deleted"_s.arg(verb, earlier.target);
                add(Finding::Kind::Import, rel, import.source, import.line, reason);
                found.last().atRunTime = godot;
                break;
            }
        }
    }
}

// ---- Docs that still name what's gone (not in Kognit) ---------------------

// Whether the doc `rel` records changes, so its old names are history: a
// changelog, release notes.
bool recordsChanges(const QString &rel)
{
    const QString name = rel.sliced(rel.lastIndexOf(u'/') + 1).toLower();
    for (const QString &start : {u"changelog"_s, u"changes"_s, u"history"_s, u"news"_s, u"release"_s}) {
        if (name.startsWith(start)) {
            return true;
        }
    }
    return false;
}

// Whether a doc's line is a ticked task (`- [x] Rename load`), done and so
// a record.
bool tickedTask(const QString &line)
{
    static const QRegularExpression ticked(uR"(^\s*(?:[-*+]|\d+[.)])\s+\[[xX]\])"_s);
    return ticked.match(line).hasMatch();
}

// The parts of a doc's line written as code: between backticks (a run of
// them closes at the next run as long), [from, to).
QList<std::pair<qsizetype, qsizetype>> codeSpans(const QString &line)
{
    QList<std::pair<qsizetype, qsizetype>> spans;
    const auto runEnd = [&](qsizetype from) {
        while (from < line.size() && line.at(from) == u'`') {
            ++from;
        }
        return from;
    };
    qsizetype i = 0;
    while (i < line.size()) {
        if (line.at(i) != u'`') {
            ++i;
            continue;
        }
        const qsizetype open = runEnd(i);
        const qsizetype run = open - i;
        qsizetype k = open;
        qsizetype close = -1;
        while (k < line.size() && close < 0) {
            if (line.at(k) != u'`') {
                ++k;
                continue;
            }
            const qsizetype end = runEnd(k);
            if (end - k == run) {
                close = k;
            }
            k = end;
        }
        if (close < 0) {
            i = open; // never closed: no code
            continue;
        }
        spans.append({open, close});
        i = close + run;
    }
    return spans;
}

// Whether a name looks like code even in a sentence: `pickCodeFolder`,
// `read_file`, `CodeMap`, `utf8` (not `load`, `Report`).
bool codeLike(const QString &name)
{
    return std::any_of(name.cbegin(), name.cend(),
                       [](QChar c) {
                           return c == u'_' || c.isDigit();
                       })
        || std::any_of(name.cbegin() + 1, name.cend(), [](QChar c) {
               return c.isUpper();
           });
}

// The word just before `at` in `line`, past a `::` or `.` there: `Tree` in
// `Tree::load`. Empty when none.
QString qualifierBefore(const QString &line, qsizetype at)
{
    qsizetype end = -1;
    if (at >= 2 && line.at(at - 1) == u':' && line.at(at - 2) == u':') {
        end = at - 2;
    } else if (at >= 1 && line.at(at - 1) == u'.') {
        end = at - 1;
    }
    if (end <= 0) {
        return {};
    }
    qsizetype start = end;
    while (start > 0 && isWordChar(line.at(start - 1))) {
        --start;
    }
    return line.mid(start, end - start);
}

// One thing gone that a doc may still name: a definition, or a file.
struct Gone {
    // As findings name it: the definition's name, or the file's path.
    QString name;
    QString reason;
    // A definition's, from the map at the start, and its new name.
    std::optional<Definition> def;
    QString renamedTo;
    // A file's new place, when it moved.
    QString movedTo;
};

// Whether the definition `def` is named in `line` as code: in backticks
// or a fenced block (`fenced`), or written `Owner::name`, `name::` or
// `name(` (for a name that looks like code). `before` is the map from the
// start, for its file's text.
bool namesDefinition(const QString &line, bool fenced, const Definition &def, const CodeMap &before)
{
    const QList<std::pair<qsizetype, qsizetype>> spans = codeSpans(line);
    const auto spanAt = [&](qsizetype from, qsizetype to) -> std::optional<std::pair<qsizetype, qsizetype>> {
        if (fenced) {
            return std::pair<qsizetype, qsizetype>(0, line.size());
        }
        for (const auto &span : spans) {
            if (span.first <= from && to <= span.second) {
                return span;
            }
        }
        return std::nullopt;
    };
    // Whether a qualifier written before it may mean it: one of its types,
    // or a lower-case one (`tree.load`, `self.load`: a variable, of any
    // type); for what stands alone, its module (its file's name, or a
    // namespace its file names), as stillUses has it.
    const QString file = def.rel.sliced(def.rel.lastIndexOf(u'/') + 1);
    const QString stem = file.left(file.indexOf(u'.'));
    const auto fits = [&](const QString &qualifier) {
        if (qualifier.isEmpty()) {
            return true;
        }
        if (!def.owners.isEmpty()) {
            return def.owners.contains(qualifier) || !qualifier.at(0).isUpper();
        }
        return qualifier == stem || hasWord(before.text(def.rel), qualifier);
    };
    for (qsizetype at = line.indexOf(def.name); at >= 0; at = line.indexOf(def.name, at + 1)) {
        const qsizetype end = at + def.name.size();
        if ((at > 0 && isWordChar(line.at(at - 1))) || (end < line.size() && isWordChar(line.at(end)))) {
            continue;
        }
        const QString qualifier = qualifierBefore(line, at);
        if (!fits(qualifier)) {
            continue;
        }
        const QStringView after = QStringView(line).sliced(end);
        const bool called = after.startsWith(u'(');
        const bool path = after.startsWith(u"::");
        if (const auto span = spanAt(at, end)) {
            const QString inside = line.mid(span->first, span->second - span->first).trimmed();
            const bool alone = inside == def.name || inside == QString(def.name + u"()"_s);
            if (alone || called || path || after.startsWith(u'.') || after.startsWith(u'<') || !qualifier.isEmpty() || codeLike(def.name)) {
                return true;
            }
            continue; // a word of a command (`cargo run` for a removed `run`)
        }
        // In a sentence: only as code is written.
        if (path || (!qualifier.isEmpty() && def.owners.contains(qualifier)) || (called && codeLike(def.name))) {
            return true;
        }
    }
    return false;
}

// Whether `line`, of the doc `doc`, names the file `gone` by its path (from
// the project's folder or the doc's own), or, when `byName`, by its file
// name alone in backticks or a fenced block (`fenced`).
bool namesFile(const QString &line, bool fenced, const QString &doc, const QString &gone, bool byName)
{
    static const QRegularExpression token(uR"([A-Za-z0-9_.~/@+-]+)"_s);
    const QList<std::pair<qsizetype, qsizetype>> spans = codeSpans(line);
    const QString folder = doc.contains(u'/') ? doc.left(doc.lastIndexOf(u'/')) : QString();
    const QString fileName = gone.sliced(gone.lastIndexOf(u'/') + 1);
    for (auto match = token.globalMatch(line); match.hasNext();) {
        const QRegularExpressionMatch m = match.next();
        // A place in the file (`src/a.cpp:12`) is left out by the match;
        // the end of a sentence isn't part of the path.
        QString path = m.captured();
        while (path.endsWith(u'.') || path.endsWith(u'-')) {
            path.chop(1);
        }
        while (path.startsWith(u"./"_s)) {
            path.remove(0, 2);
        }
        if (path.contains(u'/')) {
            if (path == gone || (!folder.isEmpty() && QDir::cleanPath(folder + u'/' + path) == gone)) {
                return true;
            }
            continue;
        }
        if (byName && path == fileName) {
            const qsizetype at = m.capturedStart();
            const bool inCode = fenced || std::any_of(spans.cbegin(), spans.cend(), [&](const auto &span) {
                                    return span.first <= at && at + path.size() <= span.second;
                                });
            if (inCode) {
                return true;
            }
        }
    }
    return false;
}

// Docs (the project's Markdown) that still name a definition this change
// removed or renamed, or a code file it deleted or moved: a name that was
// defined and now is nowhere, written as code. Left alone, as records: a
// line the change itself wrote (so all of a doc it added), a line naming
// the new name too, a ticked task, a changelog.
void Turn::docsStillNaming()
{
    QList<Gone> gone;
    for (const int i : std::as_const(removedDefs)) {
        const Definition &def = beforeDefs.at(i);
        // Not a name still defined somewhere (in another language: the docs
        // may mean that one), a language's own method (`size()`), nor one
        // too short to tell from a word.
        if (def.fileLocal || def.name.size() < 3 || afterNamed.contains(def.name) || !Builtins::sharedWith(def.rel, def.name).isEmpty()) {
            continue;
        }
        const QString shown = def.function ? QString(def.name + u"()"_s) : def.name;
        Gone g;
        g.name = def.name;
        g.def = def;
        g.renamedTo = renamedTo.value(def.name);
        if (!g.renamedTo.isEmpty()) {
            g.reason = u"%1 was renamed to %2 in %3; this doc still says %4"_s.arg(shown, g.renamedTo, def.rel, def.name);
        } else if (deleted.contains(def.rel)) {
            g.reason = u"%1 was in %2, which was deleted; this doc still names it"_s.arg(shown, def.rel);
        } else {
            g.reason = u"%1 was removed from %2; this doc still names it"_s.arg(shown, def.rel);
        }
        gone.append(g);
    }
    // Each file's name there is now: a file named alone may be another.
    QSet<QString> namesNow;
    for (const QString &rel : after.files() + after.docs()) {
        namesNow.insert(rel.sliced(rel.lastIndexOf(u'/') + 1));
    }
    for (const QString &rel : sortedList(deleted)) {
        const QString fileName = rel.sliced(rel.lastIndexOf(u'/') + 1);
        QStringList movedTo;
        for (const QString &fresh : std::as_const(added)) {
            if (fresh.sliced(fresh.lastIndexOf(u'/') + 1) == fileName) {
                movedTo.append(fresh);
            }
        }
        Gone g;
        g.name = rel;
        if (movedTo.size() == 1) {
            g.movedTo = movedTo.first();
            g.reason = u"%1 was moved to %2; this doc still names its old place"_s.arg(rel, g.movedTo);
        } else {
            g.reason = u"%1 was deleted; this doc still names it"_s.arg(rel);
        }
        gone.append(g);
    }
    if (gone.isEmpty()) {
        return;
    }
    for (const QString &rel : after.docs()) {
        if (recordsChanges(rel)) {
            continue;
        }
        const QString text = after.docText(rel);
        QList<const Gone *> named;
        for (const Gone &g : std::as_const(gone)) {
            if (text.contains(g.def ? g.name : g.name.sliced(g.name.lastIndexOf(u'/') + 1))) {
                named.append(&g);
            }
        }
        if (named.isEmpty()) {
            continue;
        }
        // (A doc the change added has none: all of it is the change's.)
        const QStringList wasLines = before.docText(rel).split(u'\n');
        const QSet<QString> old(wasLines.cbegin(), wasLines.cend());
        bool fenced = false;
        const QStringList lines = text.split(u'\n');
        for (qsizetype l = 0; l < lines.size(); ++l) {
            const QString &line = lines.at(l);
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(u"```"_s) || trimmed.startsWith(u"~~~"_s)) {
                fenced = !fenced;
                continue;
            }
            if (!old.contains(line) || tickedTask(line)) {
                continue; // the change wrote it, or a task done
            }
            for (const Gone *g : std::as_const(named)) {
                if (g->def) {
                    if ((g->renamedTo.isEmpty() || !hasWord(line, g->renamedTo)) && namesDefinition(line, fenced, *g->def, before)) {
                        add(Finding::Kind::InDocs, rel, g->name, int(l + 1), g->reason, g->def->rel, g->def->line);
                    }
                    continue;
                }
                const QString fileName = g->name.sliced(g->name.lastIndexOf(u'/') + 1);
                // (A moved file keeps its name, so that is still right.)
                const bool byName = !namesNow.contains(fileName);
                if ((g->movedTo.isEmpty() || !line.contains(g->movedTo)) && namesFile(line, fenced, rel, g->name, byName)) {
                    add(Finding::Kind::InDocs, rel, g->name, int(l + 1), g->reason);
                }
            }
        }
    }
}

} // namespace

Report check(const CodeMap &before, const CodeMap &after)
{
    Report report;
    Turn turn(before, after);
    turn.readFiles();
    report.changed = sortedList(turn.changed + turn.added + turn.deleted);
    if (report.changed.isEmpty()) {
        return report;
    }
    turn.readDefinitions();
    turn.removedButUsed();
    turn.qtMembersQmlUses();
    turn.callsThatNoLongerFit();
    turn.importsOfGoneFiles();
    turn.docsStillNaming();

    // By file and line, the docs' after the code's; the same one once.
    std::stable_sort(turn.found.begin(), turn.found.end(), [](const Finding &a, const Finding &b) {
        const bool aDoc = a.kind == Finding::Kind::InDocs;
        const bool bDoc = b.kind == Finding::Kind::InDocs;
        if (aDoc != bDoc) {
            return bDoc;
        }
        return a.rel != b.rel ? a.rel < b.rel : a.line < b.line;
    });
    QSet<QString> seen;
    QHash<QString, int> perName; // by name and reason
    QMap<QString, int> moreOf;
    for (const Finding &finding : std::as_const(turn.found)) {
        if (seen.contains(QString(finding.key() + u'\n' + QString::number(finding.line)))) {
            continue;
        }
        seen.insert(QString(finding.key() + u'\n' + QString::number(finding.line)));
        int &shown = perName[QString(finding.name + u'\n' + finding.reason)];
        if (shown < MaxPerName && report.findings.size() < MaxFindings) {
            ++shown;
            report.findings.append(finding);
        } else {
            ++report.more;
            ++moreOf[finding.name];
        }
    }
    for (auto it = moreOf.cbegin(); it != moreOf.cend(); ++it) {
        report.moreOf.append({it.key(), it.value()});
    }
    std::stable_sort(report.moreOf.begin(), report.moreOf.end(), [](const auto &a, const auto &b) {
        return a.second > b.second;
    });

    // The changed file other files lean on most.
    for (const QString &rel : std::as_const(report.changed)) {
        if (turn.deleted.contains(rel)) {
            continue;
        }
        const int users = after.usedByFiles(rel);
        if (users > report.mostUsedBy) {
            report.mostUsedBy = users;
            report.mostUsed = rel;
        }
    }
    return report;
}

}
