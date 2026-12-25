#include "searchanswers.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{

// A command cut into its parts at `&&`, `||`, `;` and new lines, each part
// cut at its first `|` (what follows only filters), outside quotes.
QStringList commandParts(const QString &command)
{
    QStringList parts;
    QString part;
    QChar quote;
    bool piped = false;
    const auto finish = [&] {
        if (!part.trimmed().isEmpty()) {
            parts.append(part.trimmed());
        }
        part.clear();
        piped = false;
    };
    for (qsizetype i = 0; i < command.size(); ++i) {
        const QChar c = command.at(i);
        if (!quote.isNull()) {
            if (c == quote) {
                quote = QChar();
            } else if (c == u'\\' && quote == u'"' && i + 1 < command.size()) {
                if (!piped) {
                    part += c;
                }
                ++i;
                if (!piped) {
                    part += command.at(i);
                }
                continue;
            }
            if (!piped) {
                part += c;
            }
            continue;
        }
        if (c == u'\\' && i + 1 < command.size()) {
            if (!piped) {
                part += c;
                part += command.at(i + 1);
            }
            ++i;
            continue;
        }
        if (c == u'\'' || c == u'"') {
            quote = c;
        } else if (c == u';' || c == u'\n' || ((c == u'&' || c == u'|') && command.mid(i, 2) == QString(2, c))) {
            finish();
            if (c != u';' && c != u'\n') {
                ++i;
            }
            continue;
        } else if (c == u'|') {
            piped = true;
            continue;
        }
        if (!piped) {
            part += c;
        }
    }
    finish();
    return parts;
}

// A part's words, as the shell hands them over: quotes gone, a backslash's
// character kept (in double quotes only before `"`, `\`, `$` or a backquote,
// as in sh).
QStringList shellWords(const QString &part)
{
    QStringList words;
    QString word;
    bool inWord = false;
    QChar quote;
    for (qsizetype i = 0; i < part.size(); ++i) {
        const QChar c = part.at(i);
        if (quote == u'\'') {
            if (c == u'\'') {
                quote = QChar();
            } else {
                word += c;
            }
            continue;
        }
        if (quote == u'"') {
            if (c == u'"') {
                quote = QChar();
            } else if (c == u'\\' && i + 1 < part.size() && u"\"\\$`"_s.contains(part.at(i + 1))) {
                word += part.at(++i);
            } else {
                word += c;
            }
            continue;
        }
        if (c.isSpace()) {
            if (inWord) {
                words.append(word);
                word.clear();
                inWord = false;
            }
            continue;
        }
        inWord = true;
        if (c == u'\'' || c == u'"') {
            quote = c;
        } else if (c == u'\\' && i + 1 < part.size()) {
            word += part.at(++i);
        } else {
            word += c;
        }
    }
    if (inWord) {
        words.append(word);
    }
    return words;
}

// A part's words after what only changes how the command runs.
QStringList commandWords(const QString &part)
{
    static const QRegularExpression assignment(u"^[A-Za-z_][A-Za-z0-9_]*="_s);
    static const QSet<QString> wrappers{u"command"_s, u"rtk"_s, u"bypass"_s, u"nice"_s, u"time"_s, u"exec"_s};
    QStringList words = shellWords(part);
    for (;;) {
        if (!words.isEmpty() && (assignment.match(words.first()).hasMatch() || wrappers.contains(words.first()))) {
            words.removeFirst();
        } else if (words.size() > 1 && words.first() == u"timeout"_s) {
            words.remove(0, 2);
        } else {
            return words;
        }
    }
}

QString baseName(const QString &word)
{
    return word.mid(word.lastIndexOf(u'/') + 1);
}

} // namespace

SearchAnswers::SearchAnswers(QObject *parent)
    : QObject(parent)
{
}

std::optional<SearchAnswers::Search> SearchAnswers::fromCommand(const QString &command)
{
    static const QSet<QString> searchers{u"grep"_s, u"egrep"_s, u"fgrep"_s, u"rg"_s, u"ag"_s, u"ack"_s};
    // Options of grep and rg that take a value, so it isn't read as the pattern.
    static const QSet<QString> valued{u"-A"_s, u"-B"_s, u"-C"_s, u"-m"_s, u"-d"_s, u"-D"_s, u"-g"_s, u"-t"_s, u"-T"_s, u"-f"_s,
                                      u"-M"_s, u"-j"_s, u"--max-count"_s, u"--context"_s, u"--after-context"_s,
                                      u"--before-context"_s, u"--glob"_s, u"--iglob"_s, u"--type"_s, u"--type-not"_s,
                                      u"--include"_s, u"--exclude"_s, u"--exclude-dir"_s, u"--color"_s, u"--colour"_s,
                                      u"--max-columns"_s, u"--threads"_s, u"--max-depth"_s};
    for (const QString &part : commandParts(command)) {
        QStringList words = commandWords(part);
        if (words.size() >= 2 && words.at(0) == u"git"_s && words.at(1) == u"grep"_s) {
            words.remove(0, 2);
        } else if (!words.isEmpty() && searchers.contains(baseName(words.first()))) {
            words.removeFirst();
        } else {
            continue;
        }
        Search search;
        bool havePattern = false;
        bool optionsDone = false;
        for (qsizetype i = 0; i < words.size(); ++i) {
            const QString &w = words.at(i);
            if (!optionsDone && w == u"--"_s) {
                optionsDone = true;
                continue;
            }
            if (!optionsDone && (w == u"-e"_s || w == u"--regexp"_s) && i + 1 < words.size()) {
                if (havePattern) {
                    return std::nullopt; // several patterns: no one name
                }
                search.pattern = words.at(++i);
                havePattern = true;
                continue;
            }
            if (!optionsDone && w.startsWith(u"--regexp="_s)) {
                search.pattern = w.mid(9);
                havePattern = true;
                continue;
            }
            if (!optionsDone && valued.contains(w)) {
                ++i;
                continue;
            }
            if (!optionsDone && w.startsWith(u'-') && w != u"-"_s) {
                continue;
            }
            if (!havePattern) {
                search.pattern = w;
                havePattern = true;
            } else {
                search.paths.append(w);
            }
        }
        if (!havePattern) {
            return std::nullopt;
        }
        return search;
    }
    return std::nullopt;
}

std::optional<SearchAnswers::Read> SearchAnswers::readFromCommand(const QString &command)
{
    static const QRegularExpression sedRange(uR"(^(\d+)\s*(?:,\s*(\d+|\$))?\s*p$)"_s);
    for (const QString &part : commandParts(command)) {
        const QStringList words = commandWords(part);
        if (words.isEmpty()) {
            continue;
        }
        const QString tool = baseName(words.first());
        QStringList files;
        Read read;
        if (tool == u"sed"_s) {
            bool quiet = false;
            QString script;
            for (qsizetype i = 1; i < words.size(); ++i) {
                const QString &w = words.at(i);
                if (w == u"-n"_s) {
                    quiet = true;
                } else if (w == u"-e"_s && i + 1 < words.size()) {
                    script = words.at(++i);
                } else if (w.startsWith(u'-')) {
                    continue;
                } else if (script.isEmpty()) {
                    script = w;
                } else {
                    files.append(w);
                }
            }
            const QRegularExpressionMatch m = sedRange.match(script.trimmed());
            if (!quiet || !m.hasMatch()) {
                continue;
            }
            read.from = m.captured(1).toInt();
            read.to = m.captured(2).isEmpty() ? read.from : m.captured(2) == u"$"_s ? 0 : m.captured(2).toInt();
        } else if (tool == u"cat"_s || tool == u"head"_s) {
            for (qsizetype i = 1; i < words.size(); ++i) {
                const QString &w = words.at(i);
                if (tool == u"head"_s && w == u"-n"_s && i + 1 < words.size()) {
                    read.to = words.at(++i).toInt();
                } else if (tool == u"head"_s && w.size() > 1 && w.startsWith(u'-') && w.mid(1).toInt() > 0) {
                    read.to = w.mid(1).toInt();
                } else if (!w.startsWith(u'-')) {
                    files.append(w);
                }
            }
            if (tool == u"head"_s && read.to == 0) {
                read.to = 10;
            }
        } else {
            continue;
        }
        if (files.size() != 1) {
            continue;
        }
        read.path = files.first();
        return read;
    }
    return std::nullopt;
}

int SearchAnswers::looksIn(const QString &command)
{
    static const QSet<QString> lookers{u"cat"_s,  u"head"_s, u"tail"_s, u"sed"_s,  u"awk"_s,  u"nl"_s,   u"less"_s, u"bat"_s, u"grep"_s,
                                       u"egrep"_s, u"fgrep"_s, u"rg"_s, u"ag"_s,   u"ack"_s,  u"find"_s, u"fd"_s,   u"ls"_s,  u"tree"_s,
                                       u"wc"_s,   u"jq"_s,   u"stat"_s, u"file"_s, u"diff"_s, u"cmp"_s,  u"sort"_s, u"which"_s};
    static const QSet<QString> gitLookers{u"status"_s, u"log"_s, u"diff"_s, u"show"_s, u"blame"_s, u"grep"_s, u"ls-files"_s};
    // Neither a look of their own nor a change.
    static const QSet<QString> quiet{u"cd"_s, u"pwd"_s, u"echo"_s, u"printf"_s, u"true"_s, u"set"_s, u"export"_s};
    // Output thrown away or joined (`2>/dev/null`, `2>&1`), not a file written.
    static const QRegularExpression harmless(uR"((?:\d|&)?>>?\s*(?:/dev/null|&\d))"_s);
    static const QRegularExpression quoted(uR"('[^']*'|"(?:[^"\\]|\\.)*")"_s);
    QString bare = command;
    bare.replace(quoted, u"q"_s).remove(harmless);
    if (bare.contains(u'>') || bare.contains(u"<<"_s) || bare.contains(u"| tee"_s) || bare.contains(u"xargs"_s)) {
        return 0;
    }
    int looks = 0;
    for (const QString &part : commandParts(command)) {
        const QStringList words = commandWords(part);
        if (words.isEmpty() || words.first().startsWith(u'#') || quiet.contains(words.first())) {
            continue;
        }
        const QString tool = baseName(words.first());
        const bool inPlace = tool == u"sed"_s && std::any_of(words.cbegin() + 1, words.cend(), [](const QString &w) {
            return w.startsWith(u"-i"_s) || w.startsWith(u"--in-place"_s);
        });
        const bool acts = tool == u"find"_s && (words.contains(u"-delete"_s) || words.contains(u"-exec"_s) || words.contains(u"-execdir"_s));
        const bool git = tool == u"git"_s && words.size() > 1 && gitLookers.contains(words.at(1));
        if ((!lookers.contains(tool) && !git) || inPlace || acts) {
            return 0;
        }
        ++looks;
    }
    return looks;
}

QList<SearchAnswers::Hit> SearchAnswers::hitsIn(const QString &output, const QStringList &searchedPaths)
{
    // `path:12:text` (a path has no `:` of its own here), or `12:text` when
    // one file was searched. Context lines (`path-12-text`) aren't hits.
    static const QRegularExpression withPath(uR"(^([^:\s][^:]*):(\d+):(.*)$)"_s);
    static const QRegularExpression lineOnly(uR"(^(\d+):(.*)$)"_s);
    static const QRegularExpression bare(uR"(^[^\s:]+\.[A-Za-z0-9_+-]+$)"_s);
    QList<Hit> hits;
    const QString single = searchedPaths.size() == 1 && !QFileInfo(searchedPaths.first()).isDir() ? searchedPaths.first() : QString();
    for (const QString &raw : output.split(u'\n')) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        if (const QRegularExpressionMatch m = withPath.match(line); m.hasMatch() && !QFileInfo(m.captured(1)).suffix().isEmpty()) {
            hits.append({m.captured(1), m.captured(2).toInt(), m.captured(3)});
        } else if (const QRegularExpressionMatch n = lineOnly.match(line); n.hasMatch() && !single.isEmpty()) {
            hits.append({single, n.captured(1).toInt(), n.captured(2)});
        } else if (bare.match(line).hasMatch()) {
            hits.append({line, 0, QString()});
        }
    }
    return hits;
}

QString SearchAnswers::filePath()
{
    // GenericDataLocation, as chats.json.
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/codemap-answers.jsonl"_s;
}

void SearchAnswers::append(const QJsonObject &line)
{
    const QString path = filePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    // One short write in append mode: lines from several tabs don't mix.
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        file.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
    }
}

QVariantMap SearchAnswers::counts(int days) const
{
    QVariantMap out;
    const QStringList keys{u"answers"_s, u"followed"_s,  u"searchedAgain"_s, u"notUsed"_s, u"searchAgrees"_s,
                           u"searchMore"_s, u"lspAgrees"_s, u"lspDisagrees"_s, u"codeMap"_s,  u"searches"_s};
    QHash<QString, int> n;
    QFile file(filePath());
    if (file.open(QIODevice::ReadOnly)) {
        const QDateTime since = QDateTime::currentDateTime().addDays(-days);
        while (!file.atEnd()) {
            const QJsonObject o = QJsonDocument::fromJson(file.readLine()).object();
            if (QDateTime::fromString(o.value(u"time").toString(), Qt::ISODate) < since) {
                continue;
            }
            if (o.value(u"kind").toString() == u"turn"_s) {
                n[u"codeMap"_s] += o.value(u"codeMap").toInt();
                n[u"searches"_s] += o.value(u"searches").toInt();
                continue;
            }
            if (o.value(u"kind").toString() != u"answer"_s) {
                continue;
            }
            ++n[u"answers"_s];
            if (o.value(u"followed").toBool()) {
                ++n[u"followed"_s];
            } else if (o.value(u"searchedAgain").toBool()) {
                ++n[u"searchedAgain"_s];
            } else {
                ++n[u"notUsed"_s];
            }
            const QString search = o.value(u"search").toString();
            n[u"searchAgrees"_s] += search == u"agrees"_s;
            n[u"searchMore"_s] += search == u"more"_s;
            const QString lsp = o.value(u"languageServer").toString();
            n[u"lspAgrees"_s] += lsp == u"agrees"_s;
            n[u"lspDisagrees"_s] += lsp == u"disagrees"_s;
        }
    }
    for (const QString &key : keys) {
        out.insert(key, n.value(key));
    }
    return out;
}
