// See imports.h. Ported from Kognit's imports.rs (docs/code-map.md), with
// its comments, which say why.
//
// CommonJS counts as a module only when every `module.exports` in the file
// could be read: the import rule then hides a file's things from files that
// do not `require` it, so an export missed would make its code look unused.
// Python's imports, and a component's, are kept as ties between files only
// (`isModule` stays false): Python reaches code in ways text does not show
// (`getattr`, a framework naming a function in a string), and Nuxt brings
// things into a component unasked.
//
// Where C++ differs from the Rust: strings are UTF-16 here, so a position
// is a QChar index, not a UTF-8 byte offset, and a letter outside the BMP
// (a surrogate pair) doesn't count as part of a name. "A letter or a digit"
// is QChar::isLetterOrNumber(), which leaves out the few combining marks
// Rust's is_alphanumeric() counts. Neither changes what real code reads as.

#include "imports.h"

#include <QRegularExpression>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Imports
{

namespace
{

using Names = QList<std::pair<QString, QString>>;

// How many lines one statement may run over before the reader gives up on
// it (a bundler's `export { … }` can list hundreds of names).
constexpr int MaxStatementLines = 600;

// ---- Small text helpers, as Rust's str has them ---------------------------

// A character a JavaScript name may have.
bool inName(QChar c)
{
    return c.isLetterOrNumber() || c == u'_' || c == u'$';
}

// The lines of `text`, as Rust's str::lines() gives them: "\n" or "\r\n"
// ends a line, and a final line ending adds no empty line.
QList<QStringView> splitLines(QStringView text)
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

QStringView trimStart(QStringView s)
{
    qsizetype i = 0;
    while (i < s.size() && s[i].isSpace()) {
        ++i;
    }
    return s.sliced(i);
}

QStringView trimEnd(QStringView s)
{
    qsizetype n = s.size();
    while (n > 0 && s[n - 1].isSpace()) {
        --n;
    }
    return s.first(n);
}

QStringView trimStartAll(QStringView s, QChar c)
{
    while (s.startsWith(c)) {
        s = s.sliced(1);
    }
    return s;
}

QStringView trimEndAll(QStringView s, QChar c)
{
    while (s.endsWith(c)) {
        s.chop(1);
    }
    return s;
}

std::optional<QStringView> stripPrefix(QStringView s, QStringView prefix)
{
    if (!s.startsWith(prefix)) {
        return std::nullopt;
    }
    return s.sliced(prefix.size());
}

// Where `s` holds its first `"` or `'`, or -1.
qsizetype indexOfQuote(QStringView s)
{
    for (qsizetype i = 0; i < s.size(); ++i) {
        if (s[i] == u'"' || s[i] == u'\'') {
            return i;
        }
    }
    return -1;
}

// `s` cut at every `sep`, empty pieces kept (as Rust's split does).
QList<QStringView> split(QStringView s, QChar sep)
{
    QList<QStringView> parts;
    qsizetype start = 0;
    for (;;) {
        const qsizetype at = s.indexOf(sep, start);
        if (at < 0) {
            parts.append(s.sliced(start));
            return parts;
        }
        parts.append(s.sliced(start, at - start));
        start = at + 1;
    }
}

// `s` cut at the first `sep`: what is before it and what is after.
std::optional<std::pair<QStringView, QStringView>> splitOnce(QStringView s, QStringView sep)
{
    const qsizetype at = s.indexOf(sep);
    if (at < 0) {
        return std::nullopt;
    }
    return std::pair{s.first(at), s.sliced(at + sep.size())};
}

// The folder part of a path inside the project ("" for a file at the top).
QString folderOf(QStringView path)
{
    const qsizetype slash = path.lastIndexOf(u'/');
    return slash < 0 ? QString() : path.first(slash).toString();
}

QString concat(QStringView a, QStringView b, QStringView c = {})
{
    QString s;
    s.reserve(a.size() + b.size() + c.size());
    s.append(a);
    s.append(b);
    s.append(c);
    return s;
}

// Lower case for the ASCII letters only, as Rust's to_ascii_lowercase.
QString asciiLower(QStringView s)
{
    QString out = s.toString();
    for (QChar &c : out) {
        if (c >= u'A' && c <= u'Z') {
            c = c.toLower();
        }
    }
    return out;
}

Import made(const QString &source, const Names &names, bool whole, bool reexport = false, bool optional = false)
{
    Import i;
    i.source = source;
    i.names = names;
    i.whole = whole;
    i.reexport = reexport;
    i.optional = optional;
    return i;
}

// The imports found from `found` on start on line `line` (1-based), unless
// they already know their line.
void stampLines(Module &module, qsizetype found, int line)
{
    for (qsizetype i = found; i < module.imports.size(); ++i) {
        if (module.imports[i].line == 0) {
            module.imports[i].line = line;
        }
    }
}

// ---- ES modules: `import` and `export` -------------------------------------

// `line` after `word`, if the line starts with that word (and not with a
// longer one: `importer` is not `import`).
std::optional<QStringView> afterKeyword(QStringView line, QStringView word)
{
    if (!line.startsWith(word)) {
        return std::nullopt;
    }
    const QStringView rest = line.sliced(word.size());
    if (!rest.isEmpty() && inName(rest.front())) {
        return std::nullopt;
    }
    return rest;
}

// `piece` up to a `//` comment. A `//` after a quote is left alone: it is
// part of an address, `'https://…'`.
QStringView codeOf(QStringView piece)
{
    const qsizetype comment = piece.indexOf(u"//"_s);
    const qsizetype quote = indexOfQuote(piece);
    if (comment >= 0 && quote >= 0 && quote < comment) {
        return piece;
    }
    return comment >= 0 ? piece.first(comment) : piece;
}

// The text between the quote `text` starts with and the next one like it.
std::optional<QString> quoted(QStringView text)
{
    if (text.isEmpty() || (text.front() != u'"' && text.front() != u'\'')) {
        return std::nullopt;
    }
    const QStringView inside = text.sliced(1);
    const qsizetype end = inside.indexOf(text.front());
    if (end < 0) {
        return std::nullopt;
    }
    return inside.first(end).toString();
}

// Whether `clause` could be the names part of an import or export list:
// names, commas, braces, `*`, and nothing else. This is what tells a real
// statement from a sentence that starts with the word "import".
bool isNameList(QStringView clause)
{
    return std::all_of(clause.begin(), clause.end(), [](QChar c) {
        return c.isLetterOrNumber() || c.isSpace() || c == u'_' || c == u'$' || c == u',' || c == u'{' || c == u'}' || c == u'*';
    });
}

// The names between braces: `a, b as c, type D` as (a, a), (b, c), (D, D).
Names listedNames(QStringView inside)
{
    Names names;
    for (QStringView item : split(inside, u',')) {
        item = item.trimmed();
        // TypeScript marks a type in the list: `{ type Point, load }`.
        if (const auto after = stripPrefix(item, u"type "_s)) {
            item = *after;
        }
        item = item.trimmed();
        if (item.isEmpty()) {
            continue;
        }
        if (const auto parts = splitOnce(item, u" as "_s)) {
            names.append({parts->first.trimmed().toString(), parts->second.trimmed().toString()});
        } else {
            names.append({item.toString(), item.toString()});
        }
    }
    return names;
}

// The names part of an import: `Circle, { load, save as store }` or `* as
// shapes`. Returns the names and whether the whole module is taken under
// one name.
std::pair<Names, bool> importClause(QStringView clause)
{
    clause = clause.trimmed();
    // `import type { Point } from …` (TypeScript).
    if (const auto rest = stripPrefix(clause, u"type "_s)) {
        const QStringView start = trimStart(*rest);
        if (start.startsWith(u'{') || start.startsWith(u'*') || rest->contains(u',')) {
            clause = *rest;
        }
    }
    const qsizetype open = clause.indexOf(u'{');
    const qsizetype close = clause.lastIndexOf(u'}');
    QString outside;
    QStringView inside;
    if (open >= 0 && close >= 0 && open < close) {
        outside = concat(clause.first(open), clause.sliced(close + 1));
        inside = clause.sliced(open + 1, close - open - 1);
    } else {
        outside = clause.toString();
    }
    Names names = listedNames(inside);
    bool whole = false;
    for (QStringView part : split(outside, u',')) {
        part = part.trimmed();
        if (part.startsWith(u'*')) {
            whole = true; // `* as shapes`
        } else if (!part.isEmpty()) {
            // A bare name is the other file's default export.
            names.append({u"default"_s, part.toString()});
        }
    }
    return {names, whole};
}

// An `import` statement starting on line `at`, whose text after the word is
// `rest`. Returns how many lines it took, or 0 if this is not one.
int importStatement(const QList<QStringView> &lines, int at, QStringView rest, Module &module)
{
    // `import('./x.js')` and `import.meta` are expressions, not this.
    const QStringView start = trimStart(rest);
    if (start.startsWith(u'(') || start.startsWith(u'.')) {
        return 0;
    }
    // Gather the statement up to its string: the names may be spread over
    // several lines.
    QString clause;
    for (int n = 0; n < MaxStatementLines && at + n < lines.size(); ++n) {
        const QStringView piece = codeOf(n == 0 ? rest : lines[at + n]);
        const qsizetype quote = indexOfQuote(piece);
        if (quote < 0) {
            clause += piece;
            clause += u' ';
            if (!isNameList(clause)) {
                return 0;
            }
            continue;
        }
        clause += piece.first(quote);
        const std::optional<QString> source = quoted(piece.sliced(quote));
        if (!source) {
            return 0;
        }
        const QStringView trimmed = QStringView(clause).trimmed();
        // `import './setup.js'` brings in no names; anything else ends with
        // `from`.
        QStringView namesPart;
        if (!trimmed.isEmpty()) {
            if (!trimmed.endsWith(u"from"_s)) {
                return 0;
            }
            namesPart = trimmed.chopped(4);
            if (!isNameList(namesPart)) {
                return 0;
            }
        }
        const auto [names, whole] = importClause(namesPart);
        module.imports.append(made(*source, names, whole));
        module.lists.append({at + 1, at + 1 + n});
        module.isModule = true;
        return n + 1;
    }
    return 0;
}

// `export { a, b as c }`, with or without `from '…'`, and `export * from
// '…'`. Returns how many lines it took, or 0 if it could not be read.
int exportList(const QList<QStringView> &lines, int at, QStringView rest, Module &module)
{
    const bool star = rest.startsWith(u'*');
    QString clause;
    for (int n = 0; n < MaxStatementLines && at + n < lines.size(); ++n) {
        const QStringView piece = codeOf(n == 0 ? rest : lines[at + n]);
        // The list ends at its `}`; `export *` has none and is one line.
        QStringView listEnd;
        QStringView tail;
        if (const qsizetype close = piece.indexOf(u'}'); close >= 0) {
            listEnd = piece.first(close);
            tail = piece.sliced(close + 1);
        } else if (star) {
            tail = piece;
        } else {
            clause += piece;
            clause += u' ';
            if (!isNameList(clause)) {
                return 0;
            }
            continue;
        }
        clause += listEnd;
        if (!isNameList(clause)) {
            return 0;
        }
        const Names names = listedNames(trimStartAll(clause, u'{'));
        // What follows the list: `from '…'` hands another file's names on.
        std::optional<QString> source;
        if (const qsizetype q = indexOfQuote(tail); q >= 0) {
            source = quoted(tail.sliced(q));
        }
        if (source) {
            module.imports.append(made(*source, star ? Names() : names, star, true));
        } else if (star) {
            return 0;
        } else {
            for (const auto &[local, exported] : names) {
                module.exports.append({exported, local});
            }
        }
        module.lists.append({at + 1, at + 1 + n});
        module.isModule = true;
        return n + 1;
    }
    return 0;
}

const QStringView Modifiers[] = {u"declare", u"abstract", u"async"};
const QStringView Declarations[] = {u"function", u"class", u"const", u"let", u"var", u"interface", u"type", u"enum", u"namespace"};
const QStringView Variables[] = {u"const", u"let", u"var"};

// An `export` statement starting on line `at`. Returns how many lines it
// took (never 0: a line starting with `export` is one).
int exportStatement(const QList<QStringView> &lines, int at, QStringView rest, Module &module)
{
    rest = trimStart(rest);
    // `export type { Point }` (TypeScript) is a list like any other.
    QStringView list = rest;
    if (const auto afterType = afterKeyword(rest, u"type")) {
        const QStringView after = trimStart(*afterType);
        if (after.startsWith(u'{') || after.startsWith(u'*')) {
            list = after;
        }
    }
    if (list.startsWith(u'{') || list.startsWith(u'*')) {
        return std::max(exportList(lines, at, list, module), 1);
    }
    // A declaration: `export [default] [async] function name`, `export const
    // name`, and so on.
    bool isDefault = false;
    if (const auto after = afterKeyword(rest, u"default")) {
        rest = trimStart(*after);
        isDefault = true;
    }
    for (QStringView modifier : Modifiers) {
        if (const auto after = afterKeyword(rest, modifier)) {
            rest = trimStart(*after);
        }
    }
    std::optional<QStringView> keyword;
    QStringView after;
    for (QStringView k : Declarations) {
        if (const auto a = afterKeyword(rest, k)) {
            keyword = k;
            after = *a;
            break;
        }
    }
    if (!keyword) {
        if (isDefault) {
            // `export default App;` names something of this file; any other
            // expression (`{ … }`, `defineConfig(…)`) has no name.
            const QStringView word = trimEndAll(trimEnd(rest), u';');
            const bool isName = !word.isEmpty() && std::all_of(word.begin(), word.end(), [](QChar c) {
                return c.isLetterOrNumber() || c == u'_';
            });
            if (isName) {
                module.exports.append({u"default"_s, word.toString()});
                module.lists.append({at + 1, at + 1});
            } else {
                module.exports.append({u"default"_s, QString()});
            }
            module.isModule = true;
        }
        // Anything else is not a statement this reader knows; it may be a
        // line of text in a string that starts with the word "export".
        return 1;
    }
    module.isModule = true;
    // `export const enum Colour` (TypeScript) is an enum.
    const std::optional<QStringView> constEnum = afterKeyword(trimStart(after), u"enum");
    if (constEnum) {
        after = *constEnum;
    }
    // `function* walk`: a generator's star is not part of the name.
    after = trimStart(trimStartAll(trimStart(after), u'*'));
    qsizetype end = 0;
    while (end < after.size() && inName(after[end])) {
        ++end;
    }
    // `export default class extends Base`: a class with no name.
    QStringView name = after.first(end);
    if (name == u"extends"_s) {
        name = {};
    }
    if (name.isEmpty() && !isDefault) {
        return 1; // `export const { a, b } = …`: not followed here
    }
    module.exports.append({isDefault ? u"default"_s : name.toString(), name.toString()});
    // (`const enum` is a type, not a variable.)
    const bool variable = !constEnum && std::find(std::begin(Variables), std::end(Variables), *keyword) != std::end(Variables);
    if (variable && !name.isEmpty()) {
        Value value;
        value.keyword = keyword->toString();
        value.name = name.toString();
        value.line = at + 1;
        module.values.append(value);
    }
    return 1;
}

// `import('./page.js')` anywhere in the text: the file is loaded when that
// line runs, and everything it exports comes with it.
void dynamicImports(QStringView text, Module &module)
{
    qsizetype from = 0;
    for (;;) {
        const qsizetype at = text.indexOf(u"import("_s, from);
        if (at < 0) {
            return;
        }
        from = at + 7;
        // `reimport(` is some function's name.
        if (at > 0) {
            const QChar before = text[at - 1];
            if (inName(before) || before == u'.') {
                continue;
            }
        }
        if (const auto source = quoted(trimStart(text.sliced(from)))) {
            module.imports.append(made(*source, {}, true));
            module.imports.last().line = int(text.first(at).count(u'\n')) + 1;
        }
    }
}

// ---- CommonJS: `require` and `module.exports` ------------------------------

// What reading one line as CommonJS gave: a statement this many lines long,
// or (`unclear`) `module.exports = …` with something this reader cannot
// list.
struct Cjs {
    bool unclear = false;
    int taken = 1;
};

// A name, as JavaScript writes one: letters, digits, `_`, `$`.
QStringView jsName(QStringView text)
{
    qsizetype end = 0;
    while (end < text.size() && inName(text[end])) {
        ++end;
    }
    return text.first(end);
}

// Whether all of `text` is one name (or nothing).
bool isJsName(QStringView text)
{
    return jsName(text).size() == text.size();
}

// `require('x')` at the start of `text`: the path, and what follows the
// closing bracket.
std::optional<std::pair<QString, QStringView>> requireCall(QStringView text)
{
    const auto afterWord = stripPrefix(text, u"require"_s);
    if (!afterWord) {
        return std::nullopt;
    }
    QStringView inner = trimStart(*afterWord);
    if (!inner.startsWith(u'(')) {
        return std::nullopt;
    }
    inner = trimStart(inner.sliced(1));
    const std::optional<QString> source = quoted(inner);
    if (!source) {
        return std::nullopt;
    }
    // Past the two quotes and the path.
    const QStringView after = trimStart(inner.sliced(source->size() + 2));
    if (!after.startsWith(u')')) {
        return std::nullopt;
    }
    return std::pair{*source, after.sliced(1)};
}

// A brace and its partner (braced()).
struct Braced {
    // What is between them.
    QString inside;
    // What follows the partner on its line.
    QString tail;
    // How many lines it took.
    int taken = 0;
};

// From `rest` (which starts with `{`) and the lines after line `at`: what is
// between that brace and its partner, what follows the partner, and how
// many lines it took.
std::optional<Braced> braced(const QList<QStringView> &lines, int at, QStringView rest)
{
    QString inside;
    int depth = 0;
    for (int n = 0; n < MaxStatementLines && at + n < lines.size(); ++n) {
        const QStringView piece = codeOf(n == 0 ? rest : lines[at + n]);
        for (qsizetype i = 0; i < piece.size(); ++i) {
            const QChar c = piece[i];
            if (c == u'{') {
                ++depth;
                if (depth == 1) {
                    continue; // the opening brace itself
                }
            } else if (c == u'}') {
                if (depth == 0) {
                    return std::nullopt;
                }
                --depth;
                if (depth == 0) {
                    return Braced{inside, piece.sliced(i + 1).toString(), n + 1};
                }
            }
            if (depth >= 1) {
                inside += c;
            }
        }
        inside += u'\n';
    }
    return std::nullopt;
}

// `text` split at the commas that are not inside brackets of its own.
QStringList topLevelItems(QStringView text)
{
    QStringList items{QString()};
    int depth = 0;
    for (QChar c : text) {
        if (c == u'{' || c == u'(' || c == u'[') {
            ++depth;
        } else if (c == u'}' || c == u')' || c == u']') {
            --depth;
        } else if (c == u',' && depth == 0) {
            items.append(QString());
            continue;
        }
        items.last() += c;
    }
    QStringList trimmed;
    for (const QString &item : std::as_const(items)) {
        if (const QString t = item.trimmed(); !t.isEmpty()) {
            trimmed.append(t);
        }
    }
    return trimmed;
}

// Every `require('x')` in `text`, each as an import of the whole file (no
// name for it is written where it is). Whether there was one.
bool requiresIn(QStringView text, Module &module)
{
    bool found = false;
    qsizetype from = 0;
    for (;;) {
        const qsizetype i = text.indexOf(u"require"_s, from);
        if (i < 0) {
            return found;
        }
        from = i + 7;
        if (i > 0) {
            const QChar before = text[i - 1];
            if (inName(before) || before == u'.') {
                continue; // `myrequire(…)`, `this.require(…)`
            }
        }
        if (const auto call = requireCall(text.sliced(i))) {
            module.imports.append(made(call->first, {}, true));
            found = true;
        }
    }
}

const QStringView Declarers[] = {u"const", u"let", u"var", u"import"};
const QStringView Accessors[] = {u"async", u"get", u"set", u"static"};
const QStringView Definers[] = {u"function", u"class"};

std::optional<Cjs> commonjsStatement(const QList<QStringView> &lines, int at, Module &module)
{
    const QStringView line = codeOf(lines[at]).trimmed();
    // `const store = require('./store')`, `const { load } = require(…)`, and
    // TypeScript's `import store = require('./store')`.
    std::optional<QStringView> declared;
    for (QStringView k : Declarers) {
        if (const auto after = afterKeyword(line, k)) {
            declared = trimStart(*after);
            break;
        }
    }
    if (declared) {
        const QStringView rest = *declared;
        if (!rest.contains(u"require"_s) && !rest.startsWith(u'{')) {
            return std::nullopt;
        }
        std::optional<QString> pattern;
        QString tail;
        int taken = 1;
        if (rest.startsWith(u'{')) {
            const std::optional<Braced> b = braced(lines, at, rest);
            if (!b) {
                return std::nullopt;
            }
            pattern = b->inside;
            tail = b->tail;
            taken = b->taken;
        } else {
            tail = rest.sliced(jsName(rest).size()).toString();
        }
        QStringView value = trimStart(tail);
        if (!value.startsWith(u'=')) {
            return std::nullopt;
        }
        value = trimStart(value.sliced(1));
        const auto call = requireCall(value);
        if (!call) {
            return std::nullopt;
        }
        Names names;
        bool whole = false;
        if (pattern) {
            // `{ load, save: store, ...rest }`
            for (const QString &entry : topLevelItems(*pattern)) {
                if (entry.startsWith(u"..."_s)) {
                    whole = true;
                    continue;
                }
                // `load = fallback` gives a default; the name is `load`.
                QStringView item = entry;
                if (const qsizetype eq = item.indexOf(u'='); eq >= 0) {
                    item = item.first(eq);
                }
                item = item.trimmed();
                QStringView theirs = item;
                QStringView ours = item;
                if (const auto parts = splitOnce(item, u":"_s)) {
                    theirs = parts->first.trimmed();
                    ours = parts->second.trimmed();
                }
                if (!theirs.isEmpty() && isJsName(ours)) {
                    names.append({theirs.toString(), ours.toString()});
                }
            }
        } else {
            const QString name = jsName(rest).toString();
            const QStringView prop = call->second.startsWith(u'.') ? jsName(call->second.sliced(1)) : QStringView();
            if (!prop.isEmpty()) {
                // `const load = require('./store').load`
                names = {{prop.toString(), name}};
            } else {
                // The whole of what the file exports, under one name: its
                // default (a function, a class) or an object of its
                // functions, reached as `store.load()`.
                names = {{u"default"_s, name}};
                whole = true;
            }
        }
        module.imports.append(made(call->first, names, whole));
        module.lists.append({at + 1, at + taken});
        return Cjs{false, taken};
    }
    // `require('./setup')` for what it does when loaded, or a `require`
    // inside other code: `app.use(require('./routes'))`. (`module.exports`
    // lines are read below.)
    if (!line.startsWith(u"module.exports"_s) && requiresIn(line, module)) {
        return Cjs{false, 1};
    }
    // `module.exports.load = …` and `exports.load = …`
    std::optional<QStringView> one = stripPrefix(line, u"module.exports."_s);
    if (!one) {
        one = stripPrefix(line, u"exports."_s);
    }
    if (one) {
        const QStringView name = jsName(*one);
        QStringView value = trimStart(one->sliced(name.size()));
        if (!value.startsWith(u'=')) {
            return std::nullopt;
        }
        value = value.sliced(1);
        if (value.startsWith(u'=') || name.isEmpty()) {
            return std::nullopt; // `==`: a comparison
        }
        value = trimEndAll(value.trimmed(), u';').trimmed();
        requiresIn(value, module); // `exports.db = require('./db')`
        // `exports.load = load` names this file's `load`; anything else
        // (`= function () {…}`) defines it right there.
        QStringView local = name;
        if (!value.isEmpty() && isJsName(value)) {
            module.lists.append({at + 1, at + 1});
            local = value;
        }
        module.exports.append({name.toString(), local.toString()});
        return Cjs{false, 1};
    }
    const auto afterExports = stripPrefix(line, u"module.exports"_s);
    if (!afterExports) {
        return std::nullopt;
    }
    const QStringView rest = trimStart(*afterExports);
    if (!rest.startsWith(u'=')) {
        return std::nullopt;
    }
    QStringView value = rest.sliced(1);
    if (value.startsWith(u'=')) {
        return std::nullopt;
    }
    value = trimStart(value);
    if (value.startsWith(u'{')) {
        // `module.exports = { load, save: store, check() { … } }`
        const std::optional<Braced> b = braced(lines, at, value);
        if (!b) {
            return std::nullopt;
        }
        requiresIn(b->inside, module); // `{ db: require('./db') }`
        bool onlyNames = true;
        for (const QString &entry : topLevelItems(b->inside)) {
            if (entry.startsWith(u"..."_s)) {
                return Cjs{true, 1}; // another object's things, unlisted
            }
            QStringView item = entry;
            for (QStringView word : Accessors) {
                if (const auto after = afterKeyword(item, word)) {
                    item = trimStart(*after);
                }
            }
            item = trimStart(trimStartAll(item, u'*'));
            const std::optional<QString> quotedKey = quoted(item);
            const QString key = quotedKey ? *quotedKey : jsName(item).toString();
            if (key.isEmpty()) {
                return Cjs{true, 1};
            }
            const qsizetype keyAt = std::max<qsizetype>(item.indexOf(key), 0);
            QStringView afterKey = trimStart(item.sliced(std::min(keyAt + key.size(), item.size())));
            while (afterKey.startsWith(u'"') || afterKey.startsWith(u'\'')) {
                afterKey = afterKey.sliced(1);
            }
            afterKey = trimStart(afterKey);
            QString local = key;
            if (afterKey.startsWith(u':')) {
                const QStringView v = afterKey.sliced(1).trimmed();
                if (!v.isEmpty() && isJsName(v)) {
                    local = v.toString();
                } else {
                    onlyNames = false;
                }
            } else if (!afterKey.isEmpty()) {
                onlyNames = false; // a method with its body
            } // (else the shorthand `{ load }`)
            module.exports.append({key, local});
        }
        // What `require` returns is the object itself, with no name.
        module.exports.append({u"default"_s, QString()});
        // A list of names only: none of them is a use here. (With bodies in
        // it, the lines hold real code and stay counted.)
        if (onlyNames) {
            module.lists.append({at + 1, at + b->taken});
        }
        return Cjs{false, b->taken};
    }
    // `module.exports = require('./other')`: hands that file on.
    if (const auto call = requireCall(value)) {
        module.imports.append(made(call->first, {}, true, true));
        return Cjs{false, 1};
    }
    QStringView decl = value;
    if (const auto after = afterKeyword(decl, u"async")) {
        decl = trimStart(*after);
    }
    for (QStringView keyword : Definers) {
        if (const auto after = afterKeyword(decl, keyword)) {
            // `module.exports = function load(…)`: named or not. With no
            // name, the Outline lists it as `exports`, so that is its name.
            const QStringView name = jsName(trimStart(trimStartAll(trimStart(*after), u'*')));
            module.exports.append({u"default"_s, name.isEmpty() ? u"exports"_s : name.toString()});
            return Cjs{false, 1};
        }
    }
    const QStringView word = trimEndAll(trimEnd(value), u';');
    if (!word.isEmpty() && isJsName(word)) {
        // `module.exports = load;`
        module.exports.append({u"default"_s, word.toString()});
        module.lists.append({at + 1, at + 1});
        return Cjs{false, 1};
    }
    if (value.startsWith(u'(') || value.contains(u"=>"_s)) {
        // An arrow function: no name of its own. The Outline lists it as
        // `exports`, so that is the name it is found by.
        module.exports.append({u"default"_s, u"exports"_s});
        return Cjs{false, 1};
    }
    return Cjs{true, 1}; // `= makeRouter(…)`: what it holds is not written here
}

// Node's `require(…)` and `module.exports`. Read on any line (a `require`
// is often inside a function); the file becomes a module only if it uses
// them and every `module.exports` could be read.
void commonjs(const QList<QStringView> &lines, Module &module)
{
    bool used = false;
    bool unclear = false;
    int at = 0;
    while (at < lines.size()) {
        int taken = 1;
        const qsizetype found = module.imports.size();
        const std::optional<Cjs> read = commonjsStatement(lines, at, module);
        stampLines(module, found, at + 1);
        if (read) {
            if (read->unclear) {
                unclear = true;
            } else {
                used = true;
                taken = read->taken;
            }
        } else {
            // `Object.assign(module.exports, …)` and the like: exports this
            // reader cannot list.
            const QStringView line = codeOf(lines[at]);
            if (line.contains(u"module.exports"_s) || line.contains(u"(exports"_s)) {
                unclear = true;
            }
        }
        at += std::max(taken, 1);
    }
    if (used && !unclear) {
        module.isModule = true;
    }
}

// ---- Python ----------------------------------------------------------------

// `line` up to a `#` comment (one after a quote is left alone).
QStringView pythonCode(QStringView line)
{
    const qsizetype comment = line.indexOf(u'#');
    const qsizetype quote = indexOfQuote(line);
    if (comment >= 0 && quote >= 0 && quote < comment) {
        return line;
    }
    return comment >= 0 ? line.first(comment) : line;
}

// `a.b.c`, `.`, `..models`: a module path as Python writes one.
bool isDotted(QStringView text)
{
    return !text.isEmpty() && std::all_of(text.begin(), text.end(), [](QChar c) {
        return c.isLetterOrNumber() || c == u'_' || c == u'.';
    });
}

// The statement starting on line `at`, gathered over the lines a `(` or a
// closing `\` carries it to. Returns it and how many lines it took.
std::pair<QString, int> pythonLines(const QList<QStringView> &lines, int at)
{
    QString text;
    int open = 0;
    for (int n = 0; n < MaxStatementLines && at + n < lines.size(); ++n) {
        QStringView code = pythonCode(lines[at + n]).trimmed();
        open += int(code.count(u'(')) - int(code.count(u')'));
        bool more = open > 0;
        if (code.endsWith(u'\\')) {
            code.chop(1);
            more = true;
        }
        text += code;
        text += u' ';
        if (!more) {
            return {text, n + 1};
        }
    }
    return {text, 1};
}

int pythonStatement(const QList<QStringView> &lines, int at, Module &module)
{
    const QStringView first = trimStart(pythonCode(lines[at]));
    if (!afterKeyword(first, u"import") && !afterKeyword(first, u"from")) {
        return 0;
    }
    const std::pair<QString, int> gathered = pythonLines(lines, at);
    const QStringView text = QStringView(gathered.first).trimmed();
    if (const auto rest = afterKeyword(text, u"import")) {
        // `import os, app.models as m`
        QList<QStringView> read;
        for (QStringView part : split(*rest, u',')) {
            const auto named = splitOnce(part, u" as "_s);
            const QStringView path = (named ? named->first : part).trimmed();
            if (!isDotted(path)) {
                return 0; // a sentence, not a statement
            }
            read.append(path);
        }
        for (QStringView path : std::as_const(read)) {
            module.imports.append(made(path.toString(), {}, true));
        }
    } else if (const auto rest = afterKeyword(text, u"from")) {
        // `from .models import (Note, Tag as Label)`
        const auto parts = splitOnce(*rest, u" import "_s);
        if (!parts) {
            return 0;
        }
        const QStringView source = parts->first.trimmed();
        if (!isDotted(source)) {
            return 0;
        }
        const QStringView names = trimEndAll(trimStartAll(parts->second.trimmed(), u'('), u')');
        if (names.trimmed() == u"*"_s) {
            module.imports.append(made(source.toString(), {}, true));
        } else {
            Names listed;
            for (QStringView item : split(names, u',')) {
                item = item.trimmed();
                if (item.isEmpty()) {
                    continue;
                }
                QStringView theirs = item;
                QStringView ours = item;
                if (const auto as = splitOnce(item, u" as "_s)) {
                    theirs = as->first.trimmed();
                    ours = as->second.trimmed();
                }
                if (!isDotted(theirs) || !isDotted(ours)) {
                    return 0;
                }
                listed.append({theirs.toString(), ours.toString()});
            }
            // Each name may be a module of its own: `from app import models`
            // is the file `app/models.py`, if there is one.
            const bool onlyDots = std::all_of(source.begin(), source.end(), [](QChar c) {
                return c == u'.';
            });
            for (const auto &pair : std::as_const(listed)) {
                module.imports.append(made(concat(source, onlyDots ? QStringView() : QStringView(u"."), pair.first), {}, true, false, true));
            }
            module.imports.append(made(source.toString(), listed, false));
        }
    }
    // The lines are not marked as lists of names (as JavaScript's are): a
    // Python module hands on what it imports to whoever imports it (a
    // package's `__init__.py` is often only that), so a name imported there
    // still counts as named.
    return gathered.second;
}

// ---- Paths -----------------------------------------------------------------

// `js/ui/../store.js` as `js/store.js`. None if the path climbs out of the
// project.
std::optional<QString> tidy(QStringView path)
{
    QList<QStringView> parts;
    for (QStringView part : split(path, u'/')) {
        if (part.isEmpty() || part == u"."_s) {
            continue;
        }
        if (part == u".."_s) {
            if (parts.isEmpty()) {
                return std::nullopt;
            }
            parts.removeLast();
            continue;
        }
        parts.append(part);
    }
    QString joined;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            joined += u'/';
        }
        joined += parts[i];
    }
    return joined;
}

std::optional<int> lookUp(const QHash<QString, int> &files, const QString &path)
{
    const auto found = files.constFind(path);
    if (found == files.constEnd()) {
        return std::nullopt;
    }
    return *found;
}

// The endings a module's file may have, where the import leaves it off.
const QStringView Endings[] = {u".js", u".ts", u".tsx", u".jsx", u".mjs", u".cjs", u".mts", u".cts", u".vue", u".svelte", u".d.ts"};

// TypeScript is imported under the name it will have once built:
// `./shapes.js` for `shapes.ts`.
const std::pair<QStringView, QStringView> BuiltNames[] = {{u".js", u".ts"}, {u".js", u".tsx"}, {u".mjs", u".mts"}};

}

bool Module::listsNamesAt(int line) const
{
    for (const auto &[first, last] : lists) {
        if (line >= first && line <= last) {
            return true;
        }
    }
    return false;
}

QStringList Module::exportedAs(const QString &local) const
{
    QStringList names;
    for (const auto &[exported, name] : exports) {
        if (name == local) {
            names.append(exported);
        }
    }
    return names;
}

bool Module::defaultIsUnnamed() const
{
    for (const auto &[exported, local] : exports) {
        if (exported == u"default"_s && local.isEmpty()) {
            return true;
        }
    }
    return false;
}

Module scan(const QString &text)
{
    const QList<QStringView> lines = splitLines(text);
    Module module;
    int at = 0;
    while (at < lines.size()) {
        // These statements belong to the file itself, so they start at the
        // left edge. (That also keeps out an indented line of text in a
        // string that happens to begin with "import".)
        int used = 0;
        const qsizetype found = module.imports.size();
        if (const auto rest = afterKeyword(lines[at], u"import")) {
            used = importStatement(lines, at, *rest, module);
        } else if (const auto rest = afterKeyword(lines[at], u"export")) {
            used = exportStatement(lines, at, *rest, module);
        }
        stampLines(module, found, at + 1);
        // `used` is 0 when the line was not such a statement after all.
        at += std::max(used, 1);
    }
    dynamicImports(text, module);
    commonjs(lines, module);
    return module;
}

// Its lines are taken from their left edge (Svelte's are usually indented)
// for the import reader.
QString scriptPart(const QString &text)
{
    QString out;
    bool inside = false;
    for (QStringView line : splitLines(text)) {
        const QStringView trimmed = trimStart(line);
        const QString lower = asciiLower(trimmed);
        if (!inside && lower.startsWith(u"<script"_s)) {
            inside = !lower.contains(u"</script"_s);
        } else if (inside && lower.startsWith(u"</script"_s)) {
            inside = false;
        } else if (inside) {
            out += trimmed;
        }
        out += u'\n';
    }
    return out;
}

Module scanPython(const QString &text)
{
    const QList<QStringView> lines = splitLines(text);
    Module module;
    int at = 0;
    while (at < lines.size()) {
        const qsizetype found = module.imports.size();
        const int used = pythonStatement(lines, at, module);
        stampLines(module, found, at + 1);
        at += std::max(used, 1);
    }
    return module;
}

// `app.models` as `app/models.py` or `app/models/__init__.py`, from the
// project folder, a `src` folder, or beside the importing file; `.models`
// and `..` from the importing file's package.
std::optional<int> resolvePython(const QString &from, const QString &source, const QHash<QString, int> &files)
{
    qsizetype dots = 0;
    while (dots < source.size() && source[dots] == u'.') {
        ++dots;
    }
    QString path = source.sliced(dots);
    path.replace(u'.', u'/');
    const QString folder = folderOf(from);
    QStringList bases;
    if (dots > 0) {
        // One dot is the file's own package; each more is one up.
        QString base = folder;
        for (qsizetype i = 1; i < dots; ++i) {
            base = folderOf(base);
        }
        bases = {base};
    } else {
        bases = {QString(), u"src"_s, folder};
    }
    for (const QString &base : std::as_const(bases)) {
        const std::optional<QString> joined = tidy(concat(base, u"/", path));
        if (!joined) {
            continue;
        }
        const QStringList tries = path.isEmpty() ? QStringList{concat(*joined, u"/__init__.py")}
                                                 : QStringList{concat(*joined, u".py"), concat(*joined, u"/__init__.py")};
        for (const QString &t : tries) {
            if (const auto index = lookUp(files, tidy(t).value_or(t))) {
                return index;
            }
        }
    }
    return std::nullopt;
}

std::optional<int> resolve(const QString &from, const QString &source, const QHash<QString, int> &files)
{
    // `./icon.svg?raw`: the part after `?` is for the bundler.
    QStringView path = source;
    for (qsizetype i = 0; i < path.size(); ++i) {
        if (path[i] == u'?' || path[i] == u'#') {
            path = path.first(i);
            break;
        }
    }
    // Where the path starts from. `./` and `../` are beside the importing
    // file. `@/` and `~/` are what bundlers are usually set up to read as
    // the `src` folder; a bare path may be meant from `src` or from the
    // project folder too (it is tried, and only counts if a file is there).
    QStringList bases;
    if (path.startsWith(u"./"_s) || path.startsWith(u"../"_s)) {
        bases = {concat(folderOf(from), u"/", path)};
    } else if (path.startsWith(u'/')) {
        bases = {path.sliced(1).toString()};
    } else {
        QStringView rest = path;
        if (rest.startsWith(u"@/"_s) || rest.startsWith(u"~/"_s)) {
            rest = rest.sliced(2);
        }
        bases = {concat(u"src/", rest), rest.toString()};
    }
    for (const QString &base : std::as_const(bases)) {
        const std::optional<QString> tidied = tidy(base);
        if (!tidied) {
            continue;
        }
        const QString &file = *tidied;
        QStringList tries{file};
        for (const auto &[written, real] : BuiltNames) {
            if (file.endsWith(written)) {
                tries.append(concat(QStringView(file).chopped(written.size()), real));
            }
        }
        for (QStringView end : Endings) {
            tries.append(concat(file, end));
        }
        for (QStringView end : Endings) {
            tries.append(concat(file, u"/index", end));
        }
        for (const QString &t : std::as_const(tries)) {
            if (const auto index = lookUp(files, t)) {
                return index;
            }
        }
    }
    return std::nullopt;
}

// ---- C, C++ and QML: the files they name (not in Kognit) ------------------

Module scanIncludes(const QString &text)
{
    Module module;
    const QList<QStringView> lines = splitLines(text);
    for (qsizetype at = 0; at < lines.size(); ++at) {
        // `#include "x.h"`, `#  include "x.h"`, spaces anywhere between.
        QStringView line = trimStart(lines[at]);
        if (!line.startsWith(u'#')) {
            continue;
        }
        line = trimStart(line.sliced(1));
        if (!line.startsWith(u"include"_s)) {
            continue;
        }
        line = trimStart(line.sliced(7));
        if (!line.startsWith(u'"')) {
            continue; // `<…>`, or a macro's name
        }
        const qsizetype end = line.indexOf(u'"', 1);
        if (end > 1) {
            module.imports.append(made(line.sliced(1, end - 1).toString(), {}, true));
            module.imports.last().line = int(at) + 1;
        }
    }
    return module;
}

Module scanQmlImports(const QString &text)
{
    Module module;
    const QList<QStringView> lines = splitLines(text);
    for (qsizetype at = 0; at < lines.size(); ++at) {
        // At the left edge, as QML's imports are; `.import` is a JavaScript
        // file's own import of another.
        QStringView line = lines[at];
        if (line.startsWith(u'.')) {
            line = line.sliced(1);
        }
        const std::optional<QStringView> rest = afterKeyword(line, u"import");
        if (!rest) {
            continue;
        }
        const QStringView start = trimStart(*rest);
        if (!start.startsWith(u'"')) {
            continue; // a module: `import QtQuick`
        }
        const qsizetype end = start.indexOf(u'"', 1);
        if (end > 1) {
            module.imports.append(made(start.sliced(1, end - 1).toString(), {}, true));
            module.imports.last().line = int(at) + 1;
        }
    }
    return module;
}

QHash<QString, QStringList> fileNames(const QHash<QString, int> &files)
{
    QHash<QString, QStringList> byName;
    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        const qsizetype slash = it.key().lastIndexOf(u'/');
        byName[it.key().sliced(slash + 1)].append(it.key());
    }
    return byName;
}

std::optional<int> resolveInclude(const QString &from, const QString &source, const QHash<QString, int> &files,
                                  const QHash<QString, QStringList> &byName)
{
    if (const std::optional<QString> beside = tidy(concat(folderOf(from), u"/", source))) {
        if (const auto index = lookUp(files, *beside)) {
            return index;
        }
    }
    // `lsp/server.h` from a folder above it, through an include folder the
    // build sets: the one file whose path ends so.
    const std::optional<QString> written = tidy(source);
    if (!written || written->isEmpty()) {
        return std::nullopt;
    }
    const QString ending = u'/' + *written;
    std::optional<int> found;
    for (const QString &path : byName.value(written->sliced(written->lastIndexOf(u'/') + 1))) {
        if (path == *written || path.endsWith(ending)) {
            if (found) {
                return std::nullopt; // several: which one is meant isn't known
            }
            found = files.value(path);
        }
    }
    return found;
}

std::optional<int> resolveQmlImport(const QString &from, const QString &source, const QHash<QString, int> &files)
{
    const std::optional<QString> path = tidy(concat(folderOf(from), u"/", source));
    if (!path) {
        return std::nullopt;
    }
    if (const auto index = lookUp(files, *path)) {
        return index;
    }
    // A folder: the first file read from inside it.
    const QString inside = path->isEmpty() ? QString() : QString(*path + u'/');
    std::optional<int> first;
    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        if (it.key().startsWith(inside) && (!first || it.value() < *first)) {
            first = it.value();
        }
    }
    return first;
}

// ---- Godot: the files a script, scene or project.godot loads (not in Kognit)

namespace
{

// `line` without its comment: a script's from a `#` outside a string on, a
// scene's or project.godot's whole when it starts with `;`.
QStringView godotCode(QStringView line, bool script)
{
    if (!script) {
        return trimStart(line).startsWith(u';') ? QStringView() : line;
    }
    QChar quote;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (!quote.isNull()) {
            if (c == u'\\') {
                ++i;
            } else if (c == quote) {
                quote = QChar();
            }
        } else if (c == u'"' || c == u'\'') {
            quote = c;
        } else if (c == u'#') {
            return line.first(i);
        }
    }
    return line;
}

}

Module scanGodotPaths(const QString &text, bool script)
{
    // A project path anywhere: a scene's `path="res://player.gd"`, an
    // autoload's `"*res://global.gd"`, `preload("res://…")`.
    static const QRegularExpression projectPath(uR"re("\*?(res://[^"]+)")re"_s);
    // A script's path from its own folder, as Godot takes it in `preload`,
    // `load` and `extends`.
    static const QRegularExpression ownFolder(uR"re((?:\b(?:preload|load)\s*\(\s*|^\s*extends\s+)"(?![a-z]+://)([^"\s]+\.\w+)")re"_s);
    Module module;
    const QList<QStringView> lines = splitLines(text);
    for (qsizetype at = 0; at < lines.size(); ++at) {
        const QStringView code = godotCode(lines[at], script);
        if (!code.contains(u'"')) {
            continue;
        }
        QStringList found;
        for (auto match = projectPath.globalMatchView(code); match.hasNext();) {
            found.append(match.next().captured(1));
        }
        if (script) {
            for (auto match = ownFolder.globalMatchView(code); match.hasNext();) {
                found.append(match.next().captured(1));
            }
        }
        for (const QString &source : std::as_const(found)) {
            module.imports.append(made(source, {}, true));
            module.imports.last().line = int(at) + 1;
        }
    }
    return module;
}

Module scanBuildSources(const QString &text)
{
    // A file's path as a word of its own: `agentblast.cpp`, `"blast/x.h"`,
    // `../lsp/manager.cpp`. Not one built from a variable
    // (`${CMAKE_CURRENT_SOURCE_DIR}/x.cpp`), which can't be followed.
    static const QRegularExpression source(
        uR"re((?<![\w./${}@-])([\w.-]+(?:/[\w.-]+)*\.(?:c|cc|cpp|cxx|h|hh|hpp|hxx|m|mm|qml|js|mjs|py|qrc|ui|kt|java|rs|gd|cs|swift))(?![\w.-]))re"_s);
    Module module;
    const QList<QStringView> lines = splitLines(text);
    for (qsizetype at = 0; at < lines.size(); ++at) {
        const QStringView code = godotCode(lines[at], true); // `#` starts a comment, as in GDScript
        for (auto match = source.globalMatchView(code); match.hasNext();) {
            module.imports.append(made(match.next().captured(1), {}, true));
            module.imports.last().line = int(at) + 1;
        }
    }
    return module;
}

std::optional<int> resolveBeside(const QString &from, const QString &source, const QHash<QString, int> &files)
{
    const std::optional<QString> path = tidy(concat(folderOf(from), u"/", source));
    return path ? lookUp(files, *path) : std::nullopt;
}

std::optional<int> resolveGodotPath(const QString &from, const QString &source, const QHash<QString, int> &files)
{
    const QString projectScheme = u"res://"_s;
    if (!source.startsWith(projectScheme)) {
        return resolveBeside(from, source, files);
    }
    // `res://` is the folder of the Godot project's project.godot: the
    // nearest one above `from`, else the top.
    QString folder = folderOf(from);
    QString project;
    for (;;) {
        if (files.contains(folder.isEmpty() ? u"project.godot"_s : concat(folder, u"/project.godot"))) {
            project = folder;
            break;
        }
        if (folder.isEmpty()) {
            break;
        }
        folder = folderOf(folder);
    }
    const QStringView rest = QStringView(source).sliced(projectScheme.size());
    const std::optional<QString> path = tidy(project.isEmpty() ? rest.toString() : concat(project, u"/", rest));
    return path ? lookUp(files, *path) : std::nullopt;
}

}
