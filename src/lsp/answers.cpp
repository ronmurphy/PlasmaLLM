#include "answers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <functional>

using namespace Qt::StringLiterals;

namespace Lsp
{
namespace Answers
{

QStringList splitLines(const QString &text)
{
    QStringList lines = text.split(u'\n');
    for (QString &line : lines) {
        if (line.endsWith(u'\r')) {
            line.chop(1);
        }
    }
    return lines;
}

static bool isWordChar(QChar c)
{
    return c.isLetterOrNumber() || c == u'_';
}

// Where `word` stands alone on the line, or -1.
static qsizetype wholeWord(const QString &lineText, const QString &word)
{
    if (word.isEmpty()) {
        return -1;
    }
    qsizetype from = 0;
    while (true) {
        const qsizetype at = lineText.indexOf(word, from);
        if (at < 0) {
            return -1;
        }
        const qsizetype end = at + word.size();
        // Only where the name itself begins and ends with a word's letter
        // does a neighbour make it part of a longer name: `~Server` and
        // `operator==` end in no such letter.
        const bool before = at > 0 && isWordChar(word.front()) && isWordChar(lineText.at(at - 1));
        const bool after = end < lineText.size() && isWordChar(word.back()) && isWordChar(lineText.at(end));
        if (!before && !after) {
            return at;
        }
        from = at + 1;
    }
}

// Where the last part of a qualified name begins in it: after its last
// "::", ".", or "->", or 0.
static qsizetype lastPart(const QString &name)
{
    qsizetype best = 0;
    for (const QString &separator : {u"::"_s, u"."_s, u"->"_s}) {
        const qsizetype at = name.lastIndexOf(separator);
        if (at >= 0) {
            best = std::max(best, at + separator.size());
        }
    }
    return best < name.size() ? best : 0;
}

int columnOf(const QString &lineText, const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return 0;
    }
    const qsizetype part = lastPart(trimmed);
    if (const qsizetype at = wholeWord(lineText, trimmed); at >= 0) {
        return static_cast<int>(at + part) + 1;
    }
    if (part > 0) {
        if (const qsizetype at = wholeWord(lineText, trimmed.mid(part)); at >= 0) {
            return static_cast<int>(at) + 1;
        }
    }
    return 0;
}

static bool placeOf(const QJsonObject &location, Place *place, QString *why)
{
    // A Location has a uri and a range; a LocationLink has a target, whose
    // selection range is the name itself.
    QString uri = location.value(u"uri").toString();
    QJsonObject range = location.value(u"range").toObject();
    if (uri.isEmpty()) {
        uri = location.value(u"targetUri").toString();
        range = location.value(u"targetSelectionRange").toObject();
        if (range.isEmpty()) {
            range = location.value(u"targetRange").toObject();
        }
    }
    const QUrl url(uri);
    if (uri.isEmpty() || !url.isLocalFile()) {
        *why = uri.isEmpty() ? u"a place without a file"_s : u"a place that isn't a file: %1"_s.arg(uri);
        return false;
    }
    const QJsonObject start = range.value(u"start").toObject();
    const int line = start.value(u"line").toInt(-1);
    const int character = start.value(u"character").toInt(-1);
    if (line < 0 || character < 0) {
        *why = u"a place without a line and column"_s;
        return false;
    }
    place->path = QDir::cleanPath(url.toLocalFile());
    place->line = line + 1;
    place->column = character + 1;
    return true;
}

bool placesOf(const QJsonValue &result, QList<Place> *places, QString *why)
{
    places->clear();
    if (result.isNull() || result.isUndefined()) {
        return true;
    }
    QJsonArray items;
    if (result.isArray()) {
        items = result.toArray();
    } else if (result.isObject()) {
        items.append(result);
    } else {
        *why = u"an answer that is neither a place nor a list of them"_s;
        return false;
    }
    for (const QJsonValue &item : std::as_const(items)) {
        Place place;
        if (!item.isObject() || !placeOf(item.toObject(), &place, why)) {
            if (!item.isObject()) {
                *why = u"a list holding something other than places"_s;
            }
            return false;
        }
        // The same place twice is shown once.
        if (!places->contains(place)) {
            places->append(place);
        }
    }
    return true;
}

namespace
{

// Shows places, reading each file's lines once.
class Shower
{
public:
    explicit Shower(const QString &root)
        : m_root(QDir::cleanPath(root))
    {
    }

    bool inside(const QString &path) const
    {
        return path.startsWith(QString(m_root + u'/'));
    }

    QString shown(const QString &path) const
    {
        return inside(path) ? path.mid(m_root.size() + 1) : path;
    }

    QString line(const Place &place)
    {
        if (!inside(place.path)) {
            // A dependency or the system's: where it is says something;
            // its text isn't this project's to show.
            return u"%1:%2:%3 (outside the project)"_s.arg(place.path, QString::number(place.line), QString::number(place.column));
        }
        QString code = lines(place.path).value(place.line - 1).trimmed();
        if (code.size() > MaxCodeChars) {
            code = code.left(MaxCodeChars) + u'…';
        }
        return u"%1:%2:%3: %4"_s.arg(shown(place.path), QString::number(place.line), QString::number(place.column), code);
    }

private:
    QString m_root;
    QHash<QString, QStringList> m_lines;

    const QStringList &lines(const QString &path)
    {
        auto it = m_lines.find(path);
        if (it == m_lines.end()) {
            QStringList read;
            QFile file(path);
            if (QFileInfo(path).size() <= MaxFileBytes && file.open(QIODevice::ReadOnly)) {
                read = splitLines(QString::fromUtf8(file.readAll()));
            }
            it = m_lines.insert(path, read);
        }
        return it.value();
    }
};

QString plural(qsizetype n, const QString &one, const QString &many)
{
    return u"%1 %2"_s.arg(n).arg(n == 1 ? one : many);
}

}

// After "found no …": a server sees only its own language's code, so a C++
// property QML reads, or a JavaScript function, is "none" to qmlls (and a
// QML use of C++ to clangd). Not to be read as "there's none".
static QString otherLanguages(const QString &unseen)
{
    const QString hint = u" It reads only its own language's code, so ask code_map, which matches names across languages."_s;
    return unseen.isEmpty() ? hint : QString(u' ' + unseen + hint);
}

QString definitionText(const QList<Place> &places, const QString &root, const QString &server, const QString &unseen)
{
    if (places.isEmpty()) {
        return u"%1 found no definition there.%2"_s.arg(server, otherLanguages(unseen));
    }
    Shower shower(root);
    QStringList out;
    for (const Place &place : places) {
        out.append(shower.line(place));
    }
    return out.join(u'\n');
}

// Places sorted by file and line, the project's own files first, after
// `head` (given how many places and files, as "3 references in 2 files"),
// counted per file and cut at MaxReferences.
static QString listed(const QList<Place> &places, const QString &root, const std::function<QString(const QString &count, const QString &files)> &head,
                      const QString &one, const QString &many)
{
    Shower shower(root);
    QList<Place> sorted = places;
    std::sort(sorted.begin(), sorted.end(), [&shower](const Place &a, const Place &b) {
        // The project's own files first, then the rest, each by path.
        const bool aInside = shower.inside(a.path);
        const bool bInside = shower.inside(b.path);
        if (aInside != bInside) {
            return aInside;
        }
        if (a.path != b.path) {
            return a.path < b.path;
        }
        return a.line != b.line ? a.line < b.line : a.column < b.column;
    });

    // How many, and in which files: first, so a list cut short still says
    // which files it didn't get to.
    QList<std::pair<QString, int>> perFile;
    for (const Place &place : std::as_const(sorted)) {
        const QString name = shower.shown(place.path);
        if (perFile.isEmpty() || perFile.last().first != name) {
            perFile.append({name, 0});
        }
        ++perFile.last().second;
    }
    QStringList out;
    out.append(head(plural(sorted.size(), one, many), plural(perFile.size(), u"file"_s, u"files"_s)));
    const bool cut = sorted.size() > MaxReferences;
    if (cut) {
        constexpr int MaxFiles = 60;
        for (qsizetype i = 0; i < perFile.size() && i < MaxFiles; ++i) {
            out.append(u"  %1: %2"_s.arg(perFile.at(i).first, QString::number(perFile.at(i).second)));
        }
        if (perFile.size() > MaxFiles) {
            out.append(u"  (and %1 more)"_s.arg(plural(perFile.size() - MaxFiles, u"file"_s, u"files"_s)));
        }
        out.append(u"The first %1:"_s.arg(MaxReferences));
    }
    for (qsizetype i = 0; i < sorted.size() && i < MaxReferences; ++i) {
        out.append(shower.line(sorted.at(i)));
    }
    if (cut) {
        out.append(u"(and %1 more)"_s.arg(sorted.size() - MaxReferences));
    }
    return out.join(u'\n');
}

QString referencesText(const QList<Place> &places, const QString &root, const QString &server, const QString &unseen)
{
    if (places.isEmpty()) {
        return u"%1 found no references there.%2"_s.arg(server, otherLanguages(unseen));
    }
    return listed(
        places,
        root,
        [](const QString &count, const QString &files) {
            return u"%1 in %2, the definition included:"_s.arg(count, files);
        },
        u"reference"_s,
        u"references"_s);
}

QString implementationsText(const QList<Place> &places, const QString &root, const QString &server, const QString &unseen)
{
    if (places.isEmpty()) {
        // clangd finds none for a function that isn't virtual, and
        // rust-analyzer none for a function outside a trait.
        return u"%1 found nothing implementing it there: it answers for a class, an interface or trait, or a virtual or trait method.%2"_s.arg(
            server,
            otherLanguages(unseen));
    }
    return listed(
        places,
        root,
        [](const QString &count, const QString &files) {
            return u"%1 in %2:"_s.arg(count, files);
        },
        u"implementation"_s,
        u"implementations"_s);
}

}
}
