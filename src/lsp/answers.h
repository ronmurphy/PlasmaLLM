// From a question to a position, and from a server's answer to the tool's
// text (docs/lsp-tools.md, "What Kognit learned", 6 and 7). No server and
// no event loop here, so the tests can check every case directly.

#pragma once

#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>

namespace Lsp
{
namespace Answers
{

// References shown, at most: a name used everywhere would otherwise fill
// the agent's context.
constexpr int MaxReferences = 100;
// A line of code shown, at most, in characters.
constexpr int MaxCodeChars = 200;
// Files larger than this aren't read: generated code or data. Godot
// scripts reach a megabyte and more.
constexpr qint64 MaxFileBytes = 8 * 1024 * 1024;

// One place an answer points at.
struct Place {
    QString path; // absolute, cleaned
    int line = 0; // 1-based
    int column = 0; // 1-based, UTF-16
    bool operator==(const Place &other) const
    {
        return path == other.path && line == other.line && column == other.column;
    }
};

// A file's lines, without their line breaks (a "\r" before "\n" too).
QStringList splitLines(const QString &text);

// The 1-based column at which `name` stands on `lineText` as a word of its
// own, the first time (`load` in `reload` isn't it), or 0. A qualified
// name (`Server::kill`, `self.kill`) points at its last part, and if it
// isn't on the line whole, its last part is looked for alone. Columns are
// UTF-16 units, as a QString's are and as the protocol counts.
int columnOf(const QString &lineText, const QString &name);

// The places in a definition's or references' result: a Location, a list
// of them, a list of LocationLinks, or null. False, with why, for anything
// else.
bool placesOf(const QJsonValue &result, QList<Place> *places, QString *why);

// The tools' text. Places inside `root` are shown from it, with their line
// of code; others ("/usr/include/…") whole and marked outside the project.
// A definition's places in the server's order; references sorted by file
// and line, counted per file, and cut at MaxReferences. With none, says so,
// then `unseen` (what the server was set up not to see, Found::unseen), and
// that code_map matches names across languages, which a server doesn't.
QString definitionText(const QList<Place> &places, const QString &root, const QString &server, const QString &unseen = QString());
QString referencesText(const QList<Place> &places, const QString &root, const QString &server, const QString &unseen = QString());
// What implements the thing asked about: a class's subclasses, a virtual
// function's overrides, a trait's impls (or a type's own, from
// rust-analyzer). Listed as references are, without "the definition
// included"; with none, says what a server answers for.
QString implementationsText(const QList<Place> &places, const QString &root, const QString &server, const QString &unseen = QString());

}
}
