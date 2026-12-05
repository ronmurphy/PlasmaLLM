// See outline.h. Ported from Kognit's outline.rs (docs/code-map.md), with
// QML added (not in Kognit).
//
// How the port differs from the Rust, none of it in what it finds:
// - Rust's `&str` slices are QStringView here, and Rust's `None` for a
//   label is an empty QString (a label found is never empty).
// - Strings are UTF-16, so offsets count QChars, not UTF-8 bytes. Where a
//   name's characters are tested one by one, a surrogate pair is read as
//   the one character it is, as Rust's `char` is (firstNot).
// - Rust's `is_alphanumeric` is QChar::isLetterOrNumber, and
//   `is_whitespace` QChar::isSpace: the same for anything but a few
//   combining marks Rust counts as letters.

#include "outline.h"

#include <algorithm>
#include <initializer_list>

using namespace Qt::StringLiterals;

namespace Outline
{
namespace
{

// A list of words to look for, written in place: {u"fn", u"struct"}.
using Words = std::initializer_list<QStringView>;

// The kinds of file an outline is made for.
enum class Kind {
    None,
    Markdown,
    Rust,
    Python,
    // GDScript: Godot's language, laid out like Python.
    Gdscript,
    // JavaScript and TypeScript.
    Script,
    Go,
    Shell,
    Toml,
    Csharp,
    Java,
    // C and C++.
    Cpp,
    Kotlin,
    Swift,
    Php,
    Ruby,
    Lua,
    // Visual Basic: VB.NET, and VB6 modules and classes.
    Vb,
    // QML (not in Kognit): half of PlasmaLLM is QML.
    Qml,
};

struct Extension {
    QStringView ext;
    Kind kind;
};

const Extension extensions[] = {
    {u"md", Kind::Markdown},  {u"markdown", Kind::Markdown}, {u"rs", Kind::Rust},     {u"py", Kind::Python},    {u"gd", Kind::Gdscript},
    {u"js", Kind::Script},    {u"mjs", Kind::Script},        {u"cjs", Kind::Script},  {u"ts", Kind::Script},    {u"tsx", Kind::Script},
    {u"jsx", Kind::Script},   {u"go", Kind::Go},             {u"sh", Kind::Shell},    {u"bash", Kind::Shell},   {u"toml", Kind::Toml},
    {u"cs", Kind::Csharp},    {u"java", Kind::Java},         {u"c", Kind::Cpp},       {u"h", Kind::Cpp},        {u"cpp", Kind::Cpp},
    {u"cc", Kind::Cpp},       {u"cxx", Kind::Cpp},           {u"hpp", Kind::Cpp},     {u"hh", Kind::Cpp},       {u"kt", Kind::Kotlin},
    {u"kts", Kind::Kotlin},   {u"swift", Kind::Swift},       {u"php", Kind::Php},     {u"rb", Kind::Ruby},      {u"lua", Kind::Lua},
    {u"vb", Kind::Vb},        {u"bas", Kind::Vb},            {u"cls", Kind::Vb},      {u"frm", Kind::Vb},       {u"qml", Kind::Qml},
};

// `text` with A to Z made a to z, and nothing else changed (Rust's
// `to_ascii_lowercase`).
QString asciiLower(QStringView text)
{
    QString lower = text.toString();
    for (QChar &c : lower) {
        if (c >= u'A' && c <= u'Z') {
            c = QChar(c.unicode() + (u'a' - u'A'));
        }
    }
    return lower;
}

// The kind of file by its extension, as Rust's Path::extension finds it: a
// file name starting with a dot and with no other (".bashrc") has none.
Kind kindOf(const QString &path)
{
    QStringView name = path;
    while (name.endsWith(u'/')) {
        name.chop(1);
    }
    name = name.sliced(name.lastIndexOf(u'/') + 1);
    const qsizetype dot = name.lastIndexOf(u'.');
    if (dot <= 0) {
        return Kind::None;
    }
    const QString ext = asciiLower(name.sliced(dot + 1));
    for (const Extension &known : extensions) {
        if (known.ext == ext) {
            return known.kind;
        }
    }
    return Kind::None;
}

QStringView trimStart(QStringView text)
{
    qsizetype i = 0;
    while (i < text.size() && text.at(i).isSpace()) {
        ++i;
    }
    return text.sliced(i);
}

QStringView trimEnd(QStringView text)
{
    qsizetype n = text.size();
    while (n > 0 && text.at(n - 1).isSpace()) {
        --n;
    }
    return text.first(n);
}

QStringView trim(QStringView text)
{
    return trimEnd(trimStart(text));
}

// The parts one after the other, as Rust's format! puts them.
QString cat(Words parts)
{
    qsizetype size = 0;
    for (QStringView part : parts) {
        size += part.size();
    }
    QString out;
    out.reserve(size);
    for (QStringView part : parts) {
        out.append(part);
    }
    return out;
}

bool among(Words words, QStringView word)
{
    return std::find(words.begin(), words.end(), word) != words.end();
}

// Where the first character that `keep` doesn't keep is in `text` (its
// size if there is none). A character is a code point, as Rust's `char`
// is, so a letter outside the Basic Multilingual Plane, two QChars, is
// tested as the one letter.
template<typename Keep>
qsizetype firstNot(QStringView text, Keep keep)
{
    qsizetype i = 0;
    while (i < text.size()) {
        char32_t c = text.at(i).unicode();
        qsizetype width = 1;
        if (QChar::isHighSurrogate(c) && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
            c = QChar::surrogateToUcs4(text.at(i), text.at(i + 1));
            width = 2;
        }
        if (!keep(c)) {
            return i;
        }
        i += width;
    }
    return text.size();
}

bool isAlnum(char32_t c)
{
    return QChar::isLetterOrNumber(c);
}

// The text's lines, as Rust's `str::lines` gives them: split at "\n" or
// "\r\n", with no empty line after a last "\n".
QList<QStringView> linesOf(QStringView text)
{
    QList<QStringView> lines;
    qsizetype start = 0;
    while (start < text.size()) {
        const qsizetype end = text.indexOf(u'\n', start);
        if (end < 0) {
            lines.append(text.sliced(start));
            break;
        }
        QStringView line = text.sliced(start, end - start);
        if (line.endsWith(u'\r')) {
            line.chop(1);
        }
        lines.append(line);
        start = end + 1;
    }
    return lines;
}

// The words of `text` between white space (Rust's `split_whitespace`).
QList<QStringView> wordsOf(QStringView text)
{
    QList<QStringView> words;
    qsizetype i = 0;
    while (i < text.size()) {
        while (i < text.size() && text.at(i).isSpace()) {
            ++i;
        }
        const qsizetype start = i;
        while (i < text.size() && !text.at(i).isSpace()) {
            ++i;
        }
        if (i > start) {
            words.append(text.sliced(start, i - start));
        }
    }
    return words;
}

// In `inside`, the text after an opening `(`, where the bracket that closes
// it is, or -1.
qsizetype closingBracket(QStringView inside)
{
    int depth = 1;
    for (qsizetype i = 0; i < inside.size(); ++i) {
        if (inside.at(i) == u'(') {
            ++depth;
        } else if (inside.at(i) == u')') {
            --depth;
        }
        if (depth == 0) {
            return i;
        }
    }
    return -1;
}

// Markdown: the `#` headings, each as deep as its number of `#`s, leaving
// out lines inside fenced code blocks (a `# comment` in a shell example is
// not a heading).
QList<Item> markdown(QStringView text)
{
    QList<Item> items;
    bool inCode = false;
    const QList<QStringView> lines = linesOf(text);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QStringView trimmed = trimStart(lines.at(i));
        if (trimmed.startsWith(u"```") || trimmed.startsWith(u"~~~")) {
            inCode = !inCode;
            continue;
        }
        if (inCode) {
            continue;
        }
        qsizetype hashes = 0;
        while (hashes < trimmed.size() && trimmed.at(hashes) == u'#') {
            ++hashes;
        }
        // A heading is 1 to 6 `#`s, then a space, then its text.
        const QStringView rest = trimmed.sliced(hashes);
        if (hashes >= 1 && hashes <= 6 && rest.startsWith(u' ') && !trim(rest).isEmpty()) {
            QStringView label = trim(rest);
            while (label.endsWith(u'#')) {
                label.chop(1);
            }
            items.append({int(i + 1), int(hashes - 1), trim(label).toString()});
        }
    }
    return items;
}

// Words that may stand in front of a definition in the C-like languages
// (C#, Java, C++, Kotlin, Swift, PHP): visibility and the like.
const Words cModifiers = {
    u"public",   u"private",  u"protected", u"internal",     u"static", u"abstract", u"sealed",  u"final",       u"partial",
    u"readonly", u"virtual",  u"override",  u"async",        u"unsafe", u"extern",   u"synchronized", u"native", u"inline",
    u"constexpr", u"explicit", u"friend",   u"open",         u"data",   u"suspend",  u"fileprivate",  u"mutating", u"const",
};

// Words that start a statement, not a definition: `if (x) {` has the shape
// of a method (`name(…) {`) and must not be taken for one.
const Words controlWords = {
    u"if",     u"for",    u"foreach", u"while", u"switch", u"catch", u"using",    u"lock",   u"return", u"else",  u"do",
    u"try",    u"throw",  u"await",   u"yield", u"case",   u"delete", u"sizeof",  u"typeof", u"new",    u"when",  u"fixed",
    u"goto",   u"assert", u"function", u"with", u"super",  u"this",  u"base",     u"elif",   u"unless", u"until",
};

// TypeScript's built-in types that an arrow can only "return" in a type,
// not in code. (`null` and `undefined` are left out: `() => null` is a real
// function.)
const Words typeWords = {
    u"void", u"boolean", u"number", u"string", u"any", u"unknown", u"never", u"object", u"bigint", u"symbol",
};

// Take any of `words` (each followed by white space) off the front of
// `line`, as often as they come. Also says whether any was there (`any`).
QStringView stripWords(QStringView line, Words words, bool *any = nullptr)
{
    QStringView rest = line;
    bool found = false;
    bool again = true;
    while (again) {
        again = false;
        for (QStringView word : words) {
            if (!rest.startsWith(word)) {
                continue;
            }
            const QStringView after = rest.sliced(word.size());
            if (after.startsWith(u' ') || after.startsWith(u'\t')) {
                rest = trimStart(after);
                found = true;
                // Start again from the first word (Rust's `continue 'again`).
                again = true;
                break;
            }
        }
    }
    if (any) {
        *any = found;
    }
    return rest;
}

// The name `text` starts with: letters, digits, `_`, and `.` or `:` as in
// `Type.method` and `module::item`.
QStringView nameAt(QStringView text)
{
    QStringView name = text.first(firstNot(text, [](char32_t c) {
        return isAlnum(c) || c == U'_' || c == U'.' || c == U':';
    }));
    while (name.endsWith(u':') || name.endsWith(u'.')) {
        name.chop(1);
    }
    return name;
}

// Whether `after`, the text following a name, is what follows the name in a
// real definition of this kind. It is what tells `fn load(…)` from a line of
// prose in a multi-line string that happens to start with "fn " or "type ".
bool followsADefinition(QStringView keyword, QStringView after)
{
    const bool none = after.isEmpty();
    const auto nextIn = [&](QStringView set) {
        return !none && set.contains(after.front());
    };
    // A function's name is followed by its parameters (or by its type
    // parameters, `fn make<T>(`).
    if (keyword == u"fn" || keyword == u"def" || keyword == u"func" || keyword == u"fun") {
        return nextIn(u"(<");
    }
    // JavaScript's `function name(`; a shell's `function name {`.
    if (keyword == u"function") {
        return nextIn(u"(<{");
    }
    // `type Name = …;`, `type Name<T> = …`, `type Name: Bound;`.
    if (keyword == u"type") {
        return nextIn(u"=<:;")
            // Go: `type Tree struct {`.
            || after.startsWith(u"struct") || after.startsWith(u"interface") || after.startsWith(u"func");
    }
    if (keyword == u"mod") {
        return nextIn(u"{;");
    }
    // `struct point make(int x)` is a C function returning a struct, not a
    // struct called `point`.
    if (keyword == u"struct" || keyword == u"enum" || keyword == u"trait") {
        return none || nextIn(u"{(<;:") || after.startsWith(u"where");
    }
    // QML's inline component, `component Chip: Rectangle {` (only QML has
    // this keyword).
    if (keyword == u"component") {
        return nextIn(u":");
    }
    return true;
}

// If `line` is one of `keywords`, a space, and a name: "<keyword> <name>".
// The name runs to the first character that cannot be part of one, so
// `fn load(path: &Path)` gives `fn load`. Go's `func (t *T) Name()` keeps
// its receiver.
QString keywordAndName(QStringView line, Words keywords)
{
    for (QStringView keyword : keywords) {
        if (!line.startsWith(keyword)) {
            continue;
        }
        QStringView rest = line.sliced(keyword.size());
        // The keyword must end there: `fnord` is not `fn ord`.
        if (!rest.startsWith(u' ') && !rest.startsWith(u'\t')) {
            continue;
        }
        rest = trimStart(rest);
        // A Go method: keep `(t *T) Name`.
        if (rest.startsWith(u'(')) {
            const QStringView receiver = rest.sliced(1);
            const qsizetype close = receiver.indexOf(u')');
            if (close < 0) {
                return {};
            }
            const QStringView name = nameAt(trimStart(receiver.sliced(close + 1)));
            return name.isEmpty() ? QString() : cat({keyword, u" (", receiver.first(close), u") ", name});
        }
        const QStringView name = nameAt(rest);
        if (!name.isEmpty() && followsADefinition(keyword, trimStart(rest.sliced(name.size())))) {
            return cat({keyword, u" ", name});
        }
    }
    return {};
}

// Whether `value`, what is assigned to something, is a function:
// `function (…) {`, `(a, b) => …` or `x => …`, perhaps after `async`.
bool isFunctionValue(QStringView value)
{
    value = stripWords(trimStart(value), {u"async"});
    if (value.startsWith(u"function")) {
        return true;
    }
    // An arrow function: its parameters, then `=>` straight after them.
    // (Not `a ? b : list.find(x => x.ok)`, which only holds one.)
    QStringView afterParams;
    if (value.startsWith(u'(')) {
        // `(a, b) => …`: skip to the bracket that closes the first.
        const QStringView inside = value.sliced(1);
        const qsizetype close = closingBracket(inside);
        if (close < 0) {
            return false;
        }
        afterParams = inside.sliced(close + 1);
    } else {
        // `x => …`: one name.
        afterParams = value.sliced(nameAt(value).size());
    }
    afterParams = trimStart(afterParams);
    // TypeScript may put the return type between: `(x): number => …`.
    if (!afterParams.startsWith(u"=>")) {
        return afterParams.startsWith(u':') && afterParams.contains(u"=>");
    }
    // TypeScript also writes a function's *type* this way, in an interface
    // or a parameter list: `onDone: (ok: boolean) => void,`. What follows
    // the arrow is then a type and nothing more.
    QStringView body = trim(afterParams.sliced(2));
    while (body.endsWith(u',') || body.endsWith(u';')) {
        body.chop(1);
    }
    return !among(typeWords, body) && !body.startsWith(u"Promise<");
}

// What follows a name when it is being given a value: the text after `=`
// (or `:` in an object, if `colon`), but not `==` or `=>`. False if there
// is none.
bool valueAfter(QStringView afterName, bool colon, QStringView &value)
{
    const QStringView after = trimStart(afterName);
    if (after.startsWith(u'=') || (colon && after.startsWith(u':'))) {
        value = after.sliced(1);
        return !value.startsWith(u'=') && !value.startsWith(u'>');
    }
    return false;
}

// JavaScript and TypeScript: a function kept in a variable,
// `const load = async (path) => {` or `const load = function (path) {`.
QString scriptArrow(QStringView line)
{
    bool declared = false;
    const QStringView rest = stripWords(line, {u"const", u"let", u"var"}, &declared);
    if (!declared) {
        return {};
    }
    const QStringView name = nameAt(rest);
    QStringView value;
    if (!valueAfter(rest.sliced(name.size()), false, value)) {
        return {};
    }
    return !name.isEmpty() && isFunctionValue(value) ? cat({u"function ", name}) : QString();
}

// JavaScript: a function or class given to a property, the older ways of
// defining one. `Tree.prototype.grow = function () {` is listed as
// `Tree.grow()`; `window.load = (x) => {` and `exports.load = function` as
// `window.load()` and `exports.load()`; `window.Tree = class Tree {` as
// `class Tree`.
QString scriptAssigned(QStringView line)
{
    // The target: a dotted name, `a.b.c`.
    const qsizetype end = firstNot(line, [](char32_t c) {
        return isAlnum(c) || c == U'_' || c == U'.';
    });
    const QStringView target = line.first(end);
    const qsizetype dot = target.lastIndexOf(u'.');
    if (dot < 0) {
        return {};
    }
    QStringView object = target.first(dot);
    const QStringView name = target.sliced(dot + 1);
    if (object.isEmpty() || name.isEmpty()) {
        return {};
    }
    QStringView value;
    if (!valueAfter(line.sliced(end), false, value)) {
        return {};
    }
    value = trimStart(value);
    if (value.startsWith(u"class")) {
        // `= class Tree {`, or `= class {` named by what it is given to.
        const QString found = keywordAndName(value, {u"class"});
        return found.isEmpty() ? cat({u"class ", name}) : found;
    }
    if (!isFunctionValue(value)) {
        return {};
    }
    // `Tree.prototype.grow` is `Tree`'s `grow`; `module.exports.x` is
    // `exports.x`.
    while (object.endsWith(u".prototype")) {
        object.chop(10);
    }
    object = object.sliced(object.lastIndexOf(u'.') + 1);
    return cat({object, u".", name, u"()"});
}

// JavaScript and TypeScript: a method in a class or an object, in any of
// its forms: `load(path) {`, `load: function (path) {`, `load: (path) => {`,
// and a class field `load = (path) => {`. Only on an indented line (a
// class's or an object's body is), and never for a statement that has the
// same shape (`if (x) {`, or a call that ends in a callback,
// `setTimeout(() => {`).
QString scriptMethod(QStringView line, bool indented)
{
    if (!indented) {
        return {};
    }
    const QStringView rest = stripWords(line,
                                        {u"static", u"async", u"get", u"set", u"public", u"private", u"protected", u"readonly", u"override",
                                         u"abstract"});
    const QStringView name = nameAt(rest);
    if (name.isEmpty() || name.contains(u'.') || name.contains(u':') || among(controlWords, name)) {
        return {};
    }
    const QStringView after = rest.sliced(name.size());
    // `name: function…`, `name: (…) =>`, `name = (…) =>`.
    QStringView value;
    if (valueAfter(after, true, value)) {
        return isFunctionValue(value) ? cat({name, u"()"}) : QString();
    }
    // `name(params) {`: the brackets must close before the `{`. In
    // `setTimeout(() => {` they do not: that is a call.
    if (!after.startsWith(u'(')) {
        return {};
    }
    const QStringView params = after.sliced(1);
    const qsizetype close = closingBracket(params);
    if (close < 0) {
        return {};
    }
    const QStringView tail = trim(params.sliced(close + 1));
    // The body opens here, and may close here too: `area() { return 1 }`.
    // TypeScript may give the return type first: `): string {`.
    const bool isBody = tail.startsWith(u'{') || (tail.startsWith(u':') && tail.contains(u'{'));
    return isBody ? cat({name, u"()"}) : QString();
}

// Not in Kognit: whether `line` starts with an operator, so goes on from the
// line above (`<< QString()` in a chain, `: QObject(parent)` and
// `, m_timer(…)` in a constructor's initializers, `&& ready(x)`, `? a(x)`),
// or is a block comment's (` * Returns the size (in bytes)`). Such a line is
// never a definition. (`::f()`, the global `f`, is a name.)
bool goesOnFromAbove(QStringView line)
{
    if (line.startsWith(u"<<") || line.startsWith(u">>")) {
        return true;
    }
    if (line.isEmpty() || line.startsWith(u"::")) {
        return false;
    }
    return QStringView(u"&|?:,.+-*/%=^!").contains(line.front());
}

// Not in Kognit: a C-family line without its comments, `// why` and
// `/* why */`, outside strings, so what ends the code is seen: `void
// Server::a(int x) // why` ends with its `)`.
QStringView uncommented(QStringView line)
{
    QChar quote;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (!quote.isNull()) {
            if (c == u'\\') {
                ++i;
            } else if (c == quote) {
                quote = QChar();
            }
            continue;
        }
        if (c == u'"') {
            quote = c;
        } else if (c == u'\'') {
            // A character, `'x'` or `'\n'`; a `'` that quotes no one
            // character (`1'000`) quotes nothing.
            const qsizetype width = i + 1 < line.size() && line.at(i + 1) == u'\\' ? 3 : 2;
            if (i + width < line.size() && line.at(i + width) == u'\'') {
                i += width;
            }
        } else if (c == u'/' && i + 1 < line.size() && line.at(i + 1) == u'/') {
            return trimEnd(line.first(i));
        } else if (c == u'/' && i + 1 < line.size() && line.at(i + 1) == u'*') {
            const qsizetype end = line.indexOf(u"*/", i + 2);
            // One that runs on past the line ends the code here; one that
            // closes on it is cut out only if code follows, which is rare,
            // so the line is kept as it is then.
            if (end < 0 || trim(line.sliced(end + 2)).isEmpty()) {
                return trimEnd(line.first(i));
            }
            i = end + 1;
        }
    }
    return line;
}

// Not in Kognit: whether `inside`, what is in the brackets after a name, is
// a call's arguments rather than a definition's parameters. Parameters are
// types and names; arguments may hold a lambda (`[](…)`, `[this] {`), a
// member's call (`v.begin()`, `p->size()`), a string, an address
// (`&QTimer::timeout`) or `this`, which parameters never do.
bool looksLikeArguments(QStringView inside)
{
    // What the last character that isn't white space was: `[` and `&` right
    // after a `(` or `,` start an argument (a lambda, an address); after a
    // type they are a parameter's (`int a[]`, `const Foo &x`).
    QChar before = u'(';
    for (qsizetype i = 0; i < inside.size(); ++i) {
        const QChar c = inside.at(i);
        if (c.isSpace()) {
            continue;
        }
        if (c == u'"' || c == u'\'') {
            return true;
        }
        if ((c == u'[' || c == u'&') && (before == u'(' || before == u',')) {
            return true;
        }
        const bool arrow = c == u'-' && inside.sliced(i).startsWith(u"->");
        if (c == u'.' || arrow) {
            // A member, then its `(`. (Not `...`, the rest of the
            // arguments, in a parameter list.)
            const QStringView member = inside.sliced(i + (arrow ? 2 : 1));
            const qsizetype end = firstNot(member, [](char32_t m) {
                return isAlnum(m) || m == U'_';
            });
            if (end > 0 && trimStart(member.sliced(end)).startsWith(u'(')) {
                return true;
            }
        }
        // `this`, as a word of its own.
        if (c == u't' && inside.sliced(i).startsWith(u"this") && !(before.isLetterOrNumber() || before == u'_')
            && (i + 4 == inside.size() || !(inside.at(i + 4).isLetterOrNumber() || inside.at(i + 4) == u'_'))) {
            return true;
        }
        before = c;
    }
    return false;
}

// Not in Kognit: whether `after`, what follows the brackets after a name,
// calls on what they gave: `->start(` in
// `QThreadPool::globalInstance()->start([this] {`, or `.add(`. After a
// definition's parameters come `{`, `const`, `override`, a constructor's
// `:`, or a trailing return type, `-> int {` (`-> decltype(x)` too), but
// never a member's call.
bool callsOnIt(QStringView after)
{
    const bool arrow = after.startsWith(u"->");
    if (!arrow && !after.startsWith(u'.')) {
        return false;
    }
    const QStringView member = trimStart(after.sliced(arrow ? 2 : 1));
    const qsizetype end = firstNot(member, [](char32_t c) {
        return isAlnum(c) || c == U'_';
    });
    return end > 0 && member.first(end) != u"decltype" && trimStart(member.sliced(end)).startsWith(u'(');
}

// Not in Kognit: whether `inside`, what follows a name's `(`, closes it and
// has a whole body after it on the line, as a short method has in its class:
// `int c() const { return 0; }`, a constructor's `X::X(int a) : m_a(a) {}`,
// or `auto f() -> int { return 1; }`. (A call ending in a lambda, `run(0,
// [] { go(); });`, closes its own `(` only at the end, and ends with `;`.)
bool bodyOnTheLine(QStringView inside)
{
    const qsizetype close = closingBracket(inside);
    if (close < 0 || !inside.endsWith(u'}')) {
        return false;
    }
    QStringView after = trimStart(inside.sliced(close + 1));
    for (bool again = true; again;) {
        again = false;
        for (QStringView word : Words{u"const", u"volatile", u"override", u"final", u"noexcept", u"&&", u"&"}) {
            const bool symbol = !word.front().isLetter();
            if (after.startsWith(word) && (symbol || after.size() == word.size() || !(after.at(word.size()).isLetterOrNumber() || after.at(word.size()) == u'_'))) {
                after = trimStart(after.sliced(word.size()));
                again = true;
                break;
            }
        }
    }
    if (after.startsWith(u'{')) {
        return true;
    }
    // Initializers, or a trailing return type, then the body.
    return ((after.startsWith(u':') && !after.startsWith(u"::")) || after.startsWith(u"->")) && after.contains(u'{');
}

// C#, Java, C and C++: a type by its keyword, or a function or method by its
// shape, `<type> <name>(…)` ending the way a definition does (`{`, `)` with
// the brace on the next line, or C#'s `=> …`) and not the way a statement or
// a declaration does (`;`).
QString cFamily(QStringView line)
{
    if (goesOnFromAbove(line)) {
        return {};
    }
    // An annotation or attribute may stand on the same line, in front. Not
    // in Kognit: a comment at the end is no part of the code.
    QStringView rest = uncommented(line);
    while (rest.startsWith(u'@') || rest.startsWith(u'[')) {
        qsizetype end = 0;
        if (rest.startsWith(u'[')) {
            end = rest.indexOf(u']');
            if (end < 0) {
                return {};
            }
            ++end;
        } else {
            end = firstNot(rest, [](char32_t c) {
                return !QChar::isSpace(c);
            });
            if (end == rest.size()) {
                return {};
            }
        }
        rest = trimStart(rest.sliced(end));
    }
    bool hadModifier = false;
    rest = stripWords(rest, cModifiers, &hadModifier);
    // `enum class Colour` (C++) is an enum.
    const bool enumClass = rest.startsWith(u"enum class ");
    const QString typed = enumClass ? cat({u"enum ", rest.sliced(11)}) : QString();
    const QString found =
        keywordAndName(enumClass ? QStringView(typed) : rest, {u"class", u"struct", u"interface", u"enum", u"record", u"namespace"});
    if (!found.isEmpty()) {
        // Not in Kognit: `class QObject;`, `friend class Model;` and `enum
        // class Colour : int;` declare a type defined elsewhere. (Not
        // `struct X { int a; };`, nor C#'s `record Point(int X, int Y);` or
        // `namespace Shop;`, which define one.)
        if (!found.startsWith(u"namespace ") && !found.startsWith(u"record ")) {
            const qsizetype comment = rest.indexOf(u"//");
            const QStringView code = trimEnd(comment < 0 ? rest : rest.first(comment));
            if (code.endsWith(u';') && !code.contains(u'{') && !code.contains(u'(')) {
                return {};
            }
        }
        return found;
    }
    const qsizetype open = rest.indexOf(u'(');
    if (open < 0) {
        return {};
    }
    const QStringView tail = trimEnd(rest);
    // Not in Kognit: or ends with a `)` and qualifiers, its brace on the next
    // line, as Qt and KDE write a method: `QString Session::cwd() const`,
    // `) override`, `) const noexcept`.
    QStringView unqualified = tail;
    bool qualified = false;
    for (bool again = true; again;) {
        again = false;
        for (QStringView word : Words{u"const", u"volatile", u"override", u"final", u"noexcept"}) {
            if (!unqualified.endsWith(word)) {
                continue;
            }
            const QStringView before = unqualified.chopped(word.size());
            // A word of its own: `)const` or `) const`, not `isConst`.
            if (!before.isEmpty() && (before.back().isSpace() || before.back() == u')')) {
                unqualified = trimEnd(before);
                qualified = again = true;
                break;
            }
        }
    }
    const bool endsLikeOne = tail.endsWith(u'{') || tail.endsWith(u')') || (tail.contains(u"=>") && !tail.endsWith(u','))
        || (qualified && unqualified.endsWith(u')')) || bodyOnTheLine(rest.sliced(open + 1));
    if (!endsLikeOne) {
        return {};
    }
    // In front of the `(`: the return type's words, then the name.
    const QList<QStringView> words = wordsOf(rest.first(open));
    if (words.isEmpty()) {
        return {};
    }
    QStringView name = words.last();
    const qsizetype typeCount = words.size() - 1;
    // Not in Kognit: a pointer or reference return type written against the
    // name, as Qt and KDE write it: `QQuickWindow *Inspector::window() const`,
    // `const QStringList &Sprites::frameOf(…)`. The `*` or `&` is the type's.
    // (A line that starts with one goes on from above: goesOnFromAbove.)
    while (typeCount > 0 && (name.startsWith(u'*') || name.startsWith(u'&'))) {
        name = name.sliced(1);
    }
    if (name.isEmpty()) {
        return {};
    }
    const auto isTypeWord = [](QStringView word) {
        return firstNot(word, [](char32_t c) {
                   return isAlnum(c) || (c < 0x80 && QStringView(u"_<>,[]?*&:.").contains(QChar(char16_t(c))));
               })
            == word.size();
    };
    const bool isName = firstNot(name,
                                 [](char32_t c) {
                                     return isAlnum(c) || c == U'_' || c == U':' || c == U'~';
                                 })
            == name.size()
        && !(name.front() >= u'0' && name.front() <= u'9');
    if (!isName || !std::all_of(words.begin(), words.begin() + typeCount, isTypeWord)) {
        return {};
    }
    if (among(controlWords, name) || (typeCount > 0 && among(controlWords, words.first()))) {
        return {};
    }
    // What is in the brackets, and what follows them.
    const QStringView inside = rest.sliced(open + 1);
    const qsizetype close = closingBracket(inside);
    const QStringView brackets = close < 0 ? inside : inside.first(close);
    if (close >= 0 && callsOnIt(trimStart(inside.sliced(close + 1)))) {
        return {};
    }
    // A name with nothing in front is a call (`Run(x)`), unless it had a
    // modifier (a constructor, `public Tree(…)`) or is C++'s `Tree::Tree(`.
    // Not in Kognit: or is a destructor written in its class, `~Tree() {`.
    const bool destructor = name.startsWith(u'~') && name.size() > 1 && firstNot(name.sliced(1), [](char32_t c) {
        return isAlnum(c) || c == U'_';
    }) == name.size() - 1;
    // Not in Kognit: or is a constructor in its class with its initializers
    // on the line, `Item(int a) : m_a(a) {}`, as only a constructor has a
    // `:` after its `)`.
    const QStringView afterClose = close < 0 ? QStringView() : trimStart(inside.sliced(close + 1));
    const bool initializers = afterClose.startsWith(u':') && !afterClose.startsWith(u"::");
    if (typeCount == 0 && !hadModifier && !destructor && initializers) {
        if (looksLikeArguments(brackets)) {
            return {};
        }
    } else if (typeCount == 0 && !hadModifier && !destructor) {
        if (!name.contains(u"::")) {
            return {};
        }
        // Not in Kognit: a qualified name with nothing in front is
        // `Tree::Tree(`, or `Tree::grow(` with its return type on the line
        // above, but also a call that ends in a lambda's `{`:
        // `std::stable_sort(v.begin(), v.end(), [](int a, int b) {` or
        // `QObject::connect(a, &A::done, this, [this] {`. Such a definition
        // is outside its class, where parameters have no default values, so
        // arguments make it a call. And nothing in `std::` is defined here.
        if (name.startsWith(u"std::") || looksLikeArguments(brackets)) {
            return {};
        }
    }
    return cat({name, u"()"});
}

// Not in Kognit: GDScript's constants and variables at the script's top
// level, `const MAX_HP`, `var speed`: `static var` too (listed as `var`, as
// `static func` is as `func`), and behind annotations, `@export var`,
// `@export_range(0, 10) var`, `@onready var`. Only on a line that isn't
// indented, so a function's own `var` is left out (as are an inner class's).
QString gdscriptMember(QStringView line)
{
    QStringView rest = line;
    // Annotations, perhaps with arguments: `@export`, `@export_range(0, 10)`.
    while (rest.startsWith(u'@')) {
        QStringView after = rest.sliced(1 + firstNot(rest.sliced(1), [](char32_t c) {
                                            return isAlnum(c) || c == U'_';
                                        }));
        if (after.startsWith(u'(')) {
            const qsizetype close = closingBracket(after.sliced(1));
            if (close < 0) {
                return {};
            }
            after = after.sliced(close + 2);
        }
        // An annotation on a line of its own (`@tool`, `@export_group("x")`)
        // stands for nothing here.
        if (!after.startsWith(u' ') && !after.startsWith(u'\t')) {
            return {};
        }
        rest = trimStart(after);
    }
    rest = stripWords(rest, {u"static"});
    for (QStringView keyword : Words{u"var", u"const"}) {
        if (!rest.startsWith(keyword)) {
            continue;
        }
        const QStringView after = rest.sliced(keyword.size());
        if (!after.startsWith(u' ') && !after.startsWith(u'\t')) {
            continue;
        }
        const QStringView named = trimStart(after);
        const QStringView name = named.first(firstNot(named, [](char32_t c) {
            return isAlnum(c) || c == U'_';
        }));
        if (name.isEmpty() || name.front().isDigit()) {
            return {};
        }
        // What follows the name: its type (`: int`), its value (`= 3`,
        // `:= 3`), Godot 3's `setget`, a comment, or nothing. Not prose.
        const QStringView next = trimStart(named.sliced(name.size()));
        const bool ends = next.isEmpty() || next.startsWith(u':') || next.startsWith(u'=') || next.startsWith(u'#') || next.startsWith(u';')
            || next.startsWith(u"setget");
        return ends ? cat({keyword, u" ", name}) : QString();
    }
    return {};
}

// The `>` that closes the `<` just before `inside`, or -1 if none does.
// The arrow of a function type (`<T : () -> Unit>`) is not one.
qsizetype closingAngle(QStringView inside)
{
    int depth = 1;
    for (qsizetype i = 0; i < inside.size(); ++i) {
        if (inside.at(i) == u'<') {
            ++depth;
        } else if (inside.at(i) == u'>' && !(i > 0 && inside.at(i - 1) == u'-')) {
            --depth;
        }
        if (depth == 0) {
            return i;
        }
    }
    return -1;
}

// Kotlin's annotations in front of a definition, perhaps with arguments:
// `@Volatile`, `@Suppress("x")`, `@file:JvmName("A")`. Empty if nothing
// follows them. Not in Kognit.
QStringView kotlinAnnotations(QStringView line)
{
    QStringView rest = line;
    while (rest.startsWith(u'@')) {
        QStringView after = rest.sliced(1 + firstNot(rest.sliced(1), [](char32_t c) {
                                            return isAlnum(c) || c == U'_' || c == U'.' || c == U':';
                                        }));
        if (after.startsWith(u'(')) {
            const qsizetype close = closingBracket(after.sliced(1));
            if (close < 0) {
                return {};
            }
            after = after.sliced(close + 2);
        }
        if (!after.startsWith(u' ') && !after.startsWith(u'\t')) {
            return {};
        }
        rest = trimStart(after);
    }
    return rest;
}

// A Kotlin name and the receiver in front of it, written as Kognit writes
// `fun JsonObject.str`: `JsonElement?.pretty` and `List<T>.second` give
// `JsonElement.pretty` and `List.second`, so the map can take the owner
// from it. (Kognit stops at the `?` or the `<`.) `after` is what follows.
// Not in Kognit.
QString kotlinReceiver(QStringView text, QStringView &after)
{
    QString name;
    QStringView rest = text;
    for (;;) {
        const qsizetype size = firstNot(rest, [](char32_t c) {
            return isAlnum(c) || c == U'_';
        });
        if (size == 0) {
            break;
        }
        name += rest.first(size);
        rest = rest.sliced(size);
        // A receiver's type arguments and `?`, when a `.` and a name follow.
        QStringView next = rest;
        if (next.startsWith(u'<')) {
            const qsizetype close = closingAngle(next.sliced(1));
            if (close < 0) {
                break;
            }
            next = next.sliced(close + 2);
        }
        if (next.startsWith(u'?')) {
            next = next.sliced(1);
        }
        if (next.size() < 2 || next.front() != u'.' || !(next.at(1).isLetter() || next.at(1) == u'_')) {
            break;
        }
        name += u'.';
        rest = next.sliced(1);
    }
    after = rest;
    return name;
}

// Kotlin. Not in Kognit: annotations on the line, `fun interface`,
// `companion object`, receivers with a `?` or type arguments, type
// parameters with type parameters of their own, names in backquotes,
// `typealias`, and `val` and `var` at the top level.
QString kotlin(QStringView line, bool indented)
{
    static const Words own = {u"enum",     u"sealed",   u"annotation", u"inner",  u"value",  u"operator",
                              u"infix",    u"tailrec",  u"external",   u"actual", u"expect", u"lateinit"};
    // Annotations and modifiers, in either order: `@Volatile private var`,
    // `private @Volatile var`.
    QStringView rest = line;
    do {
        // Kotlin's own: `enum class`, `sealed class`, `inline fun`…
        rest = stripWords(stripWords(kotlinAnnotations(rest), cModifiers), own);
    } while (rest.startsWith(u'@'));
    const auto startsWithWord = [](QStringView text, QStringView word) {
        return text.startsWith(word) && (text.sliced(word.size()).startsWith(u' ') || text.sliced(word.size()).startsWith(u'\t'));
    };
    // `fun interface Name {`: an interface with one method, listed as an
    // interface so its method goes under it. (Not `fun interface (…)`,
    // which Kognit lists as a function.)
    if (startsWithWord(rest, u"fun") && startsWithWord(trimStart(rest.sliced(3)), u"interface")) {
        const QStringView interface = trimStart(rest.sliced(3));
        const QStringView name = trimStart(interface.sliced(9));
        if (!name.isEmpty() && (name.front().isLetter() || name.front() == u'_')) {
            rest = interface;
        }
    }
    // `companion object {`, or `companion object Name {`: the map gives its
    // members to the class around it.
    if (startsWithWord(rest, u"companion")) {
        const QStringView object = trimStart(rest.sliced(9));
        const QStringView named = object.sliced(std::min<qsizetype>(6, object.size()));
        if (!object.startsWith(u"object") || (!named.isEmpty() && (named.front().isLetterOrNumber() || named.front() == u'_'))) {
            return {};
        }
        const QStringView after = trimStart(named);
        const QStringView name = after.first(firstNot(after, [](char32_t c) {
            return isAlnum(c) || c == U'_';
        }));
        if (!name.isEmpty()) {
            return cat({u"object ", name});
        }
        return after.isEmpty() || after.startsWith(u'{') || after.startsWith(u':') ? u"object Companion"_s : QString();
    }
    if (startsWithWord(rest, u"fun") || (!indented && (startsWithWord(rest, u"val") || startsWithWord(rest, u"var")))) {
        const QStringView keyword = rest.first(3);
        QStringView named = trimStart(rest.sliced(3));
        // `fun <T> name(…)`: the type parameters come before the name.
        if (named.startsWith(u'<')) {
            const qsizetype close = closingAngle(named.sliced(1));
            if (close < 0) {
                return {};
            }
            named = trimStart(named.sliced(close + 2));
        }
        QStringView after;
        const QString name = kotlinReceiver(named, after);
        if (keyword == u"fun") {
            // Not in Kognit: a name in backquotes, as tests are often named
            // (fun `adds two numbers`() {), perhaps after a receiver.
            const QStringView quoted = !name.isEmpty() && after.startsWith(u".`") ? after.sliced(1) : after;
            if (quoted.startsWith(u'`') && (name.isEmpty() || quoted.size() < after.size())) {
                const qsizetype close = quoted.indexOf(u'`', 1);
                const bool called = close > 1 && trimStart(quoted.sliced(close + 1)).startsWith(u'(');
                return called ? cat({u"fun ", name, name.isEmpty() ? QStringView() : QStringView(u"."), quoted.first(close + 1)}) : QString();
            }
            // Read as Kognit reads it, with the receiver made plain.
            return keywordAndName(cat({u"fun ", name, after}), {u"fun"});
        }
        // `val` and `var` at the top level, as GDScript's are: followed by
        // a type (`: Int`), a value (`= 3`), a delegate (`by lazy {`) or
        // nothing. Not `val (a, b) = pair`.
        if (name.isEmpty() || name.front().isDigit()) {
            return {};
        }
        const QStringView next = trimStart(after);
        const bool ends = next.isEmpty() || next.startsWith(u':') || next.startsWith(u'=') || next.startsWith(u';') || next.startsWith(u"//")
            || startsWithWord(next, u"by");
        return ends ? cat({keyword, u" ", name}) : QString();
    }
    // Not in Kognit: `typealias Handler = (String) -> Unit`, `typealias
    // Table<T> = Map<String, T>`.
    if (startsWithWord(rest, u"typealias")) {
        const QStringView named = trimStart(rest.sliced(9));
        const QStringView name = named.first(firstNot(named, [](char32_t c) {
            return isAlnum(c) || c == U'_';
        }));
        const QStringView next = trimStart(named.sliced(name.size()));
        const bool real = !name.isEmpty() && !name.front().isDigit() && (next.startsWith(u'=') || next.startsWith(u'<'));
        return real ? cat({u"typealias ", name}) : QString();
    }
    return keywordAndName(rest, {u"class", u"interface", u"object"});
}

// Ruby: `def name`, `def self.name`, `class Name`, `module Name`.
QString ruby(QStringView line)
{
    if (!line.startsWith(u"def ")) {
        return keywordAndName(line, {u"class", u"module"});
    }
    QStringView rest = trimStart(line.sliced(4));
    if (rest.startsWith(u"self.")) {
        rest = rest.sliced(5);
    }
    // A Ruby method's name may end in `?`, `!` or `=`.
    const qsizetype end = firstNot(rest, [](char32_t c) {
        return isAlnum(c) || c == U'_' || c == U'?' || c == U'!';
    });
    return end > 0 ? cat({u"def ", rest.first(end)}) : QString();
}

// Visual Basic: `Sub Name`, `Function Name`, `Class Name` and the like,
// behind any modifiers, in any letter case.
QString visualBasic(QStringView line)
{
    static const Words modifiers = {
        u"public",    u"private",  u"protected", u"friend",   u"shared",    u"overrides",   u"overridable", u"mustoverride",   u"notoverridable",
        u"overloads", u"partial",  u"shadows",   u"static",   u"readonly",  u"writeonly",   u"default",     u"async",          u"iterator",
        u"mustinherit", u"notinheritable",
    };
    const QList<QStringView> words = wordsOf(line);
    qsizetype at = 0;
    if (at == words.size()) {
        return {};
    }
    QStringView word = words.at(at++);
    while (among(modifiers, asciiLower(word))) {
        if (at == words.size()) {
            return {};
        }
        word = words.at(at++);
    }
    // `End Sub`, `Exit Function` and `Declare Function` start with another
    // word, so they never get this far as a keyword.
    const QString lower = asciiLower(word);
    QStringView keyword;
    if (lower == u"sub") {
        keyword = u"Sub";
    } else if (lower == u"function") {
        keyword = u"Function";
    } else if (lower == u"property") {
        keyword = u"Property";
    } else if (lower == u"class") {
        keyword = u"Class";
    } else if (lower == u"module") {
        keyword = u"Module";
    } else if (lower == u"structure") {
        keyword = u"Structure";
    } else if (lower == u"interface") {
        keyword = u"Interface";
    } else if (lower == u"enum") {
        keyword = u"Enum";
    } else {
        return {};
    }
    if (at == words.size()) {
        return {};
    }
    QStringView next = words.at(at++);
    // VB6: `Property Get Name()`.
    if (keyword == u"Property" && among({u"get", u"let", u"set"}, asciiLower(next))) {
        if (at == words.size()) {
            return {};
        }
        next = words.at(at++);
    }
    const QStringView name = nameAt(next);
    return name.isEmpty() ? QString() : cat({keyword, u" ", name});
}

// The QML name `text` starts with: an id's or a property's, which begin with
// a small letter or `_` and hold only letters, digits and `_`. Empty if
// there is none.
QStringView qmlName(QStringView text)
{
    const QStringView name = text.first(firstNot(text, [](char32_t c) {
        return isAlnum(c) || c == U'_';
    }));
    return !name.isEmpty() && (name.front().isLower() || name.front() == u'_') ? name : QStringView();
}

// QML (not in Kognit): functions, signals, properties, inline components,
// enums, and the ids objects are known by. Bindings (`width: 100`), signal
// handlers (`onClicked: …`) and objects without an id are left out: they
// are most of a QML file, and nothing refers to them by name.
QString qml(QStringView line)
{
    // `function name(…)`, `signal name(…)` or `signal name`,
    // `component Name: Base {`, `enum Name {`.
    const QString found = keywordAndName(line, {u"function", u"signal", u"component", u"enum"});
    if (!found.isEmpty()) {
        return found;
    }
    // What may follow a property's or an id's name: nothing, a comment, `;`,
    // and for a property its value (`: …`). Not prose, which goes on with
    // more words.
    const auto ends = [](QStringView after, bool value) {
        after = trimStart(after);
        return after.isEmpty() || after.startsWith(u';') || after.startsWith(u"//") || (value && after.startsWith(u':'));
    };
    // `property type name`, perhaps with `readonly`, `required` or `default`
    // in front; `property alias name` has the same shape.
    const QStringView rest = stripWords(line, {u"readonly", u"required", u"default"});
    if (rest.startsWith(u"property") && (rest.sliced(8).startsWith(u' ') || rest.sliced(8).startsWith(u'\t'))) {
        // The type: `int`, `list<Item>`, `Kirigami.Action`.
        const QStringView typed = trimStart(rest.sliced(8));
        const QList<QStringView> words = wordsOf(typed);
        if (words.size() < 2) {
            return {};
        }
        const QStringView after = trimStart(typed.sliced(words.first().size()));
        const QStringView name = qmlName(after);
        return !name.isEmpty() && ends(after.sliced(name.size()), true) ? cat({u"property ", name}) : QString();
    }
    // `id: name`: the object the file refers to by that name. (`code` puts
    // it at its object's depth.) Not `id: "all",` in a JavaScript object.
    if (line.startsWith(u"id")) {
        const QStringView colon = trimStart(line.sliced(2));
        if (colon.startsWith(u':')) {
            const QStringView after = trimStart(colon.sliced(1));
            const QStringView name = qmlName(after);
            return !name.isEmpty() && ends(after.sliced(name.size()), false) ? cat({u"id ", name}) : QString();
        }
    }
    return {};
}

// If `line` (with its indentation taken off) starts a definition, the label
// for it: the keyword and the name, as written. Empty if it doesn't.
QString definition(Kind kind, QStringView line, bool indented)
{
    switch (kind) {
    case Kind::Rust: {
        // Skip what may stand in front of the keyword.
        QStringView rest = line;
        if (rest.startsWith(u"pub")) {
            // `pub`, `pub(crate)`, `pub(in path)`.
            const QStringView after = rest.sliced(3);
            if (after.startsWith(u'(')) {
                const QStringView inner = after.sliced(1);
                const qsizetype close = inner.indexOf(u')');
                if (close < 0) {
                    return {};
                }
                rest = trimStart(inner.sliced(close + 1));
            } else {
                rest = trimStart(after);
            }
            // `pubx` is not `pub x`: something must have been skipped.
            if (rest.size() == after.size()) {
                return {};
            }
        }
        for (QStringView word : Words{u"default ", u"const ", u"async ", u"unsafe ", u"extern \"C\" "}) {
            // `const NAME: T` is a constant, not `const fn`: only skip
            // `const` when `fn` follows the modifiers.
            if (rest.startsWith(word)) {
                const QStringView after = rest.sliced(word.size());
                if (word != u"const " || after.contains(u"fn ")) {
                    rest = trimStart(after);
                }
            }
        }
        const QString found = keywordAndName(rest, {u"fn", u"struct", u"enum", u"trait", u"mod", u"type", u"macro_rules!"});
        if (!found.isEmpty()) {
            return found;
        }
        // `impl Trait for Type {`: the whole header is the name.
        if (!rest.startsWith(u"impl")) {
            return {};
        }
        QStringView header = rest.sliced(4);
        if (!header.startsWith(u' ') && !header.startsWith(u'<')) {
            return {};
        }
        const qsizetype brace = header.indexOf(u'{');
        header = trim(brace < 0 ? header : header.first(brace));
        return cat({u"impl ", header}).trimmed();
    }
    case Kind::Python:
        return keywordAndName(line.startsWith(u"async ") ? line.sliced(6) : line, {u"def", u"class"});
    case Kind::Gdscript: {
        const QString found = keywordAndName(line.startsWith(u"static ") ? line.sliced(7) : line, {u"func", u"class", u"class_name", u"signal", u"enum"});
        return found.isEmpty() && !indented ? gdscriptMember(line) : found;
    }
    case Kind::Script: {
        const QStringView rest = stripWords(line, {u"export", u"default", u"declare", u"abstract"});
        const QStringView plain = stripWords(rest, {u"async"});
        // A generator, `function* walk()` or `function *walk()`, is a
        // function: read it without its star.
        bool isGenerator = false;
        QString generator;
        if (plain.startsWith(u"function")) {
            const QStringView after = trimStart(plain.sliced(8));
            if (after.startsWith(u'*')) {
                isGenerator = true;
                generator = cat({u"function ", trimStart(after.sliced(1))});
            }
        }
        QString found = keywordAndName(isGenerator ? QStringView(generator) : plain,
                                       {u"function", u"class", u"interface", u"enum", u"type", u"namespace"});
        // `export default class extends Base {`: a class with no name.
        if (found == u"class extends") {
            found.clear();
        }
        if (found.isEmpty()) {
            found = scriptArrow(rest);
        }
        if (found.isEmpty()) {
            found = scriptAssigned(rest);
        }
        if (found.isEmpty()) {
            found = scriptMethod(rest, indented);
        }
        return found;
    }
    case Kind::Csharp:
    case Kind::Java:
    case Kind::Cpp:
        return cFamily(line);
    case Kind::Kotlin:
        return kotlin(line, indented);
    case Kind::Swift:
        return keywordAndName(stripWords(line, cModifiers), {u"func", u"class", u"struct", u"enum", u"protocol", u"extension"});
    case Kind::Php:
        return keywordAndName(stripWords(line, cModifiers), {u"function", u"class", u"interface", u"trait"});
    case Kind::Ruby:
        return ruby(line);
    case Kind::Lua:
        return keywordAndName(line.startsWith(u"local ") ? line.sliced(6) : line, {u"function"});
    case Kind::Vb:
        return visualBasic(line);
    case Kind::Go:
        return keywordAndName(line, {u"func", u"type"});
    case Kind::Shell: {
        // `function name` or `name() {`.
        const QString found = keywordAndName(line, {u"function"});
        if (!found.isEmpty()) {
            return found;
        }
        const qsizetype parens = line.indexOf(u"()");
        if (parens < 0) {
            return {};
        }
        const QStringView name = trim(line.first(parens));
        const bool isName = !name.isEmpty()
            && firstNot(name,
                        [](char32_t c) {
                            return isAlnum(c) || c == U'_' || c == U'-';
                        })
                == name.size();
        return isName && trimStart(line.sliced(parens + 2)).startsWith(u'{') ? cat({name, u"()"}) : QString();
    }
    case Kind::Toml:
        // A table header: `[package]`, `[[bin]]`.
        return line.startsWith(u'[') && trimEnd(line).endsWith(u']') ? trim(line).toString() : QString();
    case Kind::Qml:
        return qml(line);
    case Kind::Markdown:
    case Kind::None:
        break;
    }
    return {};
}

// How many columns of indentation `line` has, a tab counting as four.
int columnsOf(QStringView line)
{
    int columns = 0;
    for (QChar c : line) {
        if (!c.isSpace()) {
            break;
        }
        columns += c == u'\t' ? 4 : 1;
    }
    return columns;
}

// Where the string that starts before `from` (just after its opening
// `quote`) ends on `line`: just after its closing quote, or the line's end.
qsizetype endOfQuoted(QStringView line, qsizetype from, QChar quote)
{
    for (qsizetype i = from; i < line.size(); ++i) {
        if (line.at(i) == u'\\') {
            ++i;
        } else if (line.at(i) == quote) {
            return i + 1;
        }
    }
    return line.size();
}

bool isNameChar(QChar c)
{
    return c.isLetterOrNumber() || c == u'_';
}

// Whether the `"` at `quote` opens a C++ raw string: `R"`, `uR"`, `u8R"`,
// `UR"` or `LR"`, not the end of a name (`fooR"`).
bool rawPrefix(QStringView line, qsizetype quote)
{
    if (quote < 1 || line.at(quote - 1) != u'R') {
        return false;
    }
    qsizetype start = quote - 1;
    if (start >= 2 && line.sliced(start - 2, 2) == u"u8") {
        start -= 2;
    } else if (start >= 1 && (line.at(start - 1) == u'u' || line.at(start - 1) == u'U' || line.at(start - 1) == u'L')) {
        start -= 1;
    }
    return start == 0 || !isNameChar(line.at(start - 1));
}

// C++: the lines inside a raw string, `R"delim(` up to `)delim"`.
QList<bool> cppStrings(const QList<QStringView> &lines)
{
    QList<bool> inside(lines.size(), false);
    enum { Code, Comment, Raw } state = Code;
    QString closing;
    qsizetype opened = -1;
    for (qsizetype l = 0; l < lines.size(); ++l) {
        const QStringView line = lines.at(l);
        inside[l] = state == Raw;
        qsizetype i = 0;
        while (i < line.size()) {
            if (state != Code) {
                const qsizetype end = line.indexOf(state == Comment ? QStringView(u"*/") : QStringView(closing), i);
                if (end < 0) {
                    break;
                }
                i = end + (state == Comment ? 2 : closing.size());
                state = Code;
                continue;
            }
            const QChar c = line.at(i);
            const QChar next = i + 1 < line.size() ? line.at(i + 1) : QChar();
            if (c == u'/' && next == u'/') {
                break;
            }
            if (c == u'/' && next == u'*') {
                state = Comment;
                i += 2;
            } else if (c == u'"' && rawPrefix(line, i)) {
                // The delimiter: up to 16 characters, none of them white
                // space, a bracket, a backslash or a quote.
                const qsizetype open = line.indexOf(u'(', i + 1);
                const QStringView delimiter = open < 0 ? QStringView() : line.sliced(i + 1, open - i - 1);
                const bool good = open >= 0 && delimiter.size() <= 16 && firstNot(delimiter, [](char32_t d) {
                    return !QChar::isSpace(d) && d != U')' && d != U'\\' && d != U'"';
                }) == delimiter.size();
                if (good) {
                    closing = cat({u")", delimiter, u"\""});
                    state = Raw;
                    opened = l;
                    i = open + 1;
                } else {
                    i = endOfQuoted(line, i + 1, c);
                }
            } else if (c == u'"' || (c == u'\'' && !(i > 0 && line.at(i - 1).isLetterOrNumber()))) {
                // A string or a character, not a digit separator (`1'000`).
                i = endOfQuoted(line, i + 1, c);
            } else {
                ++i;
            }
        }
    }
    // A raw string that never ends was misread: leave its lines as code.
    for (qsizetype l = opened + 1; state == Raw && l < lines.size(); ++l) {
        inside[l] = false;
    }
    return inside;
}

// Python: the lines inside a `"""` or `'''` string.
QList<bool> pythonStrings(const QList<QStringView> &lines)
{
    QList<bool> inside(lines.size(), false);
    QChar triple; // The quote of the string the line is in, if any.
    qsizetype opened = -1;
    for (qsizetype l = 0; l < lines.size(); ++l) {
        const QStringView line = lines.at(l);
        inside[l] = !triple.isNull();
        qsizetype i = 0;
        while (i < line.size()) {
            const QChar c = line.at(i);
            if (!triple.isNull()) {
                if (c == u'\\') {
                    i += 2;
                } else if (c == triple && line.sliced(i).startsWith(QString(3, triple))) {
                    triple = QChar();
                    i += 3;
                } else {
                    ++i;
                }
                continue;
            }
            if (c == u'#') {
                break;
            }
            if ((c == u'"' || c == u'\'') && line.sliced(i).startsWith(QString(3, c))) {
                triple = c;
                opened = l;
                i += 3;
            } else if (c == u'"' || c == u'\'') {
                i = endOfQuoted(line, i + 1, c);
            } else {
                ++i;
            }
        }
    }
    for (qsizetype l = opened + 1; !triple.isNull() && l < lines.size(); ++l) {
        inside[l] = false;
    }
    return inside;
}

// Whether a `/` at `slash` starts a regular expression rather than
// dividing: it does after an operator, a bracket, `,`, `;`, the start of
// the line, or a word like `return`.
bool startsARegex(QStringView line, qsizetype slash)
{
    const QStringView before = trimEnd(line.first(slash));
    if (before.isEmpty()) {
        return true;
    }
    const QChar last = before.back();
    if (QStringView(u"(,=:[!&|?{};+-*%<>~^").contains(last)) {
        return true;
    }
    if (!isNameChar(last)) {
        return false;
    }
    qsizetype start = before.size();
    while (start > 0 && isNameChar(before.at(start - 1))) {
        --start;
    }
    return among({u"return", u"typeof", u"case", u"in", u"of", u"delete", u"void", u"throw", u"yield", u"await", u"else", u"do"}, before.sliced(start));
}

// JavaScript and TypeScript: the lines inside a template literal (`` `…` ``),
// but not those inside its `${…}`, which are code.
QList<bool> scriptStrings(const QList<QStringView> &lines)
{
    QList<bool> inside(lines.size(), false);
    // What the text is in, innermost last: a template literal (-1), or a
    // `${…}` in one, with how many of its own braces are open (0 or more).
    QList<int> nest;
    bool comment = false;
    qsizetype opened = -1;
    for (qsizetype l = 0; l < lines.size(); ++l) {
        const QStringView line = lines.at(l);
        inside[l] = !comment && !nest.isEmpty() && nest.last() < 0;
        qsizetype i = 0;
        while (i < line.size()) {
            const QChar c = line.at(i);
            const QChar next = i + 1 < line.size() ? line.at(i + 1) : QChar();
            if (comment) {
                const qsizetype end = line.indexOf(u"*/", i);
                if (end < 0) {
                    break;
                }
                comment = false;
                i = end + 2;
            } else if (!nest.isEmpty() && nest.last() < 0) {
                // In a template literal.
                if (c == u'\\') {
                    i += 2;
                } else if (c == u'`') {
                    nest.removeLast();
                    ++i;
                } else if (c == u'$' && next == u'{') {
                    nest.append(0);
                    i += 2;
                } else {
                    ++i;
                }
            } else if (c == u'/' && next == u'/') {
                break;
            } else if (c == u'/' && next == u'*') {
                comment = true;
                i += 2;
            } else if (c == u'"' || c == u'\'') {
                i = endOfQuoted(line, i + 1, c);
            } else if (c == u'`') {
                if (nest.isEmpty()) {
                    opened = l;
                }
                nest.append(-1);
                ++i;
            } else if (c == u'{' && !nest.isEmpty()) {
                ++nest.last();
                ++i;
            } else if (c == u'}' && !nest.isEmpty()) {
                // The `}` that ends a `${…}` goes back into its template.
                if (nest.last() == 0) {
                    nest.removeLast();
                } else {
                    --nest.last();
                }
                ++i;
            } else if (c == u'/' && startsARegex(line, i)) {
                // A regular expression, which may hold quotes: `/["'`]/g`.
                qsizetype j = i + 1;
                bool inClass = false;
                for (; j < line.size(); ++j) {
                    if (line.at(j) == u'\\') {
                        ++j;
                    } else if (line.at(j) == u'[') {
                        inClass = true;
                    } else if (line.at(j) == u']') {
                        inClass = false;
                    } else if (line.at(j) == u'/' && !inClass) {
                        break;
                    }
                }
                i = j < line.size() ? j + 1 : i + 1;
            } else {
                ++i;
            }
        }
    }
    for (qsizetype l = opened + 1; !nest.isEmpty() && l < lines.size(); ++l) {
        inside[l] = false;
    }
    return inside;
}

// Not in Kognit: for each line, whether it starts inside a string that
// runs over several lines. Such a line is text, not code: `void X::y() {`
// in a test's raw string defines nothing. A string that never ends is
// taken for a misreading, and its lines are read as code after all.
QList<bool> insideStrings(Kind kind, const QList<QStringView> &lines)
{
    switch (kind) {
    case Kind::Cpp:
        return cppStrings(lines);
    case Kind::Python:
        return pythonStrings(lines);
    case Kind::Script:
        return scriptStrings(lines);
    default:
        return QList<bool>(lines.size(), false);
    }
}

// Code: each line that starts a definition, as deep as it is indented.
// Not in Kognit: a C-family line whose first `(` closes only on a line below,
// as a definition's parameters do when they wrap (`void Server::b(int x,`
// with `int y)` under it), joined with those lines, without their comments,
// for cFamily to read as one. At most 8 lines, as a signature is read;
// `last` becomes the line its `)` is on. Empty if the `(` closes on the
// line, or not in time.
QString wrappedLine(const QList<QStringView> &lines, const QList<bool> &inside, qsizetype at, qsizetype *last)
{
    const QStringView first = uncommented(trimStart(lines.at(at)));
    const qsizetype open = first.indexOf(u'(');
    if (open < 0 || goesOnFromAbove(first) || closingBracket(first.sliced(open + 1)) >= 0) {
        return {};
    }
    QString joined = first.toString();
    for (qsizetype n = at + 1; n < lines.size() && n < at + 8; ++n) {
        const QStringView raw = trim(lines.at(n));
        if (inside.at(n) || raw.isEmpty()) {
            return {};
        }
        const QStringView piece = uncommented(raw);
        if (piece.isEmpty()) {
            continue; // a comment line among the parameters
        }
        joined += QChar(u' ') + piece.toString();
        if (closingBracket(QStringView(joined).sliced(open + 1)) >= 0) {
            *last = n;
            return joined;
        }
    }
    return {};
}

QList<Item> code(Kind kind, QStringView text)
{
    const QList<QStringView> lines = linesOf(text);
    const QList<bool> inside = insideStrings(kind, lines);
    // How many columns one level of indentation is in this file: two for
    // code indented by two spaces, else four. Without it, a method two
    // spaces in would look as shallow as its class.
    int smallest = 0;
    for (qsizetype i = 0; i < lines.size() && i < 2000; ++i) {
        const QStringView line = lines.at(i);
        if (trim(line).isEmpty() || line.startsWith(u'\t') || inside.at(i)) {
            continue;
        }
        const int columns = columnsOf(line);
        if (columns > 0 && (smallest == 0 || columns < smallest)) {
            smallest = columns;
        }
    }
    const int unit = smallest == 0 || smallest > 3 ? 4 : 2;
    // GDScript: the classes and functions the line is in, by their columns,
    // innermost last, and whether each is a class.
    QList<std::pair<int, bool>> blocks;
    QList<Item> items;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (inside.at(i)) {
            continue;
        }
        const QStringView line = lines.at(i);
        const QStringView trimmed = trimStart(line);
        // Indented lines can be methods of a class; lines at the left edge
        // cannot (see scriptMethod).
        const bool indented = trimmed.size() < line.size();
        QString label = definition(kind, trimmed, indented);
        // The line the definition ends on, when it takes more than one.
        qsizetype last = i;
        if (label.isEmpty() && (kind == Kind::Cpp || kind == Kind::Java || kind == Kind::Csharp)) {
            if (const QString joined = wrappedLine(lines, inside, i, &last); !joined.isEmpty()) {
                label = definition(kind, joined, indented);
            }
            if (label.isEmpty()) {
                last = i;
            }
        }
        const int columns = columnsOf(line);
        // Not in Kognit: GDScript's `var` and `const` in an inner class, at
        // the class's own level (not a function's locals), as at the top.
        // Blank lines and comments say nothing of where a block ends.
        if (kind == Kind::Gdscript && !trimmed.isEmpty() && !trimmed.startsWith(u'#')) {
            while (!blocks.isEmpty() && blocks.last().first >= columns) {
                blocks.removeLast();
            }
            if (label.isEmpty() && indented && !blocks.isEmpty() && blocks.last().second) {
                label = gdscriptMember(trimmed);
            }
            if (label.startsWith(u"class ") || label.startsWith(u"func ")) {
                blocks.append({columns, label.startsWith(u"class ")});
            }
        }
        if (label.isEmpty()) {
            continue;
        }
        // Indentation in columns (a tab counting as four) over the file's
        // unit.
        int level = columns / unit;
        // A QML id is written a level inside its object but names the
        // object, so it goes at the object's depth, and what the object
        // holds is drawn under it.
        if (kind == Kind::Qml && label.startsWith(u"id ")) {
            level = std::max(level - 1, 0);
        }
        // Capped, so odd alignment cannot push a row out of view.
        items.append({int(i + 1), std::min(level, 6), std::move(label)});
        // Its wrapped parameters' lines are no definitions of their own.
        i = last;
    }
    return items;
}

}

bool supported(const QString &path)
{
    return kindOf(path) != Kind::None;
}

QString codeComment(const QString &path)
{
    switch (kindOf(path)) {
    case Kind::Rust:
    case Kind::Script:
    case Kind::Go:
    case Kind::Csharp:
    case Kind::Java:
    case Kind::Cpp:
    case Kind::Kotlin:
    case Kind::Swift:
    case Kind::Php:
    case Kind::Qml:
        return u"//"_s;
    case Kind::Python:
    case Kind::Gdscript:
    case Kind::Shell:
    case Kind::Ruby:
        return u"#"_s;
    case Kind::Lua:
        return u"--"_s;
    case Kind::Vb:
        return u"'"_s;
    case Kind::Markdown:
    case Kind::Toml:
    case Kind::None:
        break;
    }
    return {};
}

QList<Item> outline(const QString &path, const QString &text)
{
    const Kind kind = kindOf(path);
    switch (kind) {
    case Kind::Markdown:
        return markdown(text);
    case Kind::None:
        return {};
    default:
        return code(kind, text);
    }
}

int current(const QList<Item> &items, int line)
{
    // Searched from the end.
    for (int i = int(items.size()) - 1; i >= 0; --i) {
        if (items.at(i).line <= line) {
            return i;
        }
    }
    return -1;
}

}
