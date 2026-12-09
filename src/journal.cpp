#include "journal.h"
#include "worktrees.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr qsizetype MaxAnswerChars = 16 * 1024;
constexpr qsizetype MaxShownChars = 1500; // of one entry in an answer

// "## 14:32 · tab plasmaLLM · Claude · chat be6d298c-…": an entry's heading.
// Only this shape starts an entry, so an agent's own "## Done" inside one
// stays part of it.
const QRegularExpression &headingPattern()
{
    static const QRegularExpression pattern(u"^## (\\d\\d:\\d\\d)(?: · (.*?))?(?: · chat ([0-9A-Za-z-]+))?\\s*$"_s);
    return pattern;
}

const QRegularExpression &dayFilePattern()
{
    static const QRegularExpression pattern(u"^\\d{4}-\\d{2}-\\d{2}\\.md$"_s);
    return pattern;
}

QString excerpt(const QString &text)
{
    const QString trimmed = text.trimmed();
    return trimmed.size() > MaxShownChars ? trimmed.left(MaxShownChars) + u" …"_s : trimmed;
}
}

namespace Journal
{
QString root()
{
    // GenericDataLocation, as chats.json.
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/journal"_s;
}

namespace
{
QString shortHash(const QString &text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));
}

// The repository's first commit (the oldest, if its history joined others):
// the same in its worktrees and clones, and after it's moved or renamed.
// Empty without git or a commit.
QString firstCommit(const QString &folder)
{
    QProcess git;
    git.setProgram(u"git"_s);
    git.setArguments({u"-C"_s, folder, u"rev-list"_s, u"--max-parents=0"_s, u"HEAD"_s});
    git.start(QIODevice::ReadOnly);
    if (!git.waitForFinished(5000) || git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0) {
        git.kill();
        return {};
    }
    const QStringList roots = QString::fromLatin1(git.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
    static const QRegularExpression sha(u"^[0-9a-f]{40,64}$"_s);
    return roots.isEmpty() || !sha.match(roots.last().trimmed()).hasMatch() ? QString() : roots.last().trimmed();
}
}

namespace
{
// A journal's record of the project folders it belongs to (their main
// worktrees), so it's found by them when the first commit no longer finds it:
// a rewritten history, such as a fresh first commit before publishing.
const QString FoldersFile = u"folders.txt"_s;

QMutex &recordMutex()
{
    static QMutex mutex;
    return mutex;
}

QString mainFolder(const QString &cwd)
{
    static QMutex mutex;
    static QHash<QString, QString> known;
    const QString folder = QDir::cleanPath(cwd);
    {
        const QMutexLocker lock(&mutex);
        if (const auto it = known.constFind(folder); it != known.cend()) {
            return *it;
        }
    }
    // The main worktree, so a worktree's journal is the project's.
    QString main = folder;
    for (const Git::Worktree &tree : Git::worktrees(cwd)) {
        if (tree.main && !tree.bare) {
            main = QDir::cleanPath(tree.path);
            break;
        }
    }
    const QMutexLocker lock(&mutex);
    known.insert(folder, main);
    return main;
}

QStringList recordedFolders(const QString &journal)
{
    QFile file(journal + u'/' + FoldersFile);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    QStringList folders;
    for (const QString &line : QString::fromUtf8(file.readAll()).split(u'\n')) {
        const QString folder = line.trimmed();
        if (!folder.isEmpty() && !folder.startsWith(u'#')) {
            folders << QDir::cleanPath(folder);
        }
    }
    return folders;
}

QString recordHeader()
{
    return u"# The project folders this journal belongs to, one per line. Plasma LLM finds the journal by them when the "
           "repository's first commit has changed (a rewritten history).\n"_s;
}

// Adds `project` to an existing journal's record.
void remember(const QString &journal, const QString &project)
{
    const QMutexLocker lock(&recordMutex());
    if (!QFileInfo(journal).isDir() || recordedFolders(journal).contains(project)) {
        return;
    }
    QFile file(journal + u'/' + FoldersFile);
    const bool fresh = !file.exists() || file.size() == 0;
    if (file.open(QIODevice::Append | QIODevice::Text)) {
        file.write(((fresh ? recordHeader() : QString()) + project + u'\n').toUtf8());
    }
}

// Takes `project` out of a journal's record: another project is there now.
void forget(const QString &journal, const QString &project)
{
    const QMutexLocker lock(&recordMutex());
    QStringList folders = recordedFolders(journal);
    if (folders.removeAll(project) == 0) {
        return;
    }
    QSaveFile file(journal + u'/' + FoldersFile);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write((recordHeader() + folders.join(u'\n') + (folders.isEmpty() ? QString() : u"\n"_s)).toUtf8());
        file.commit();
    }
}

// The journal that recorded `project`, if one did.
QString recordedJournal(const QDir &dir, const QString &project)
{
    for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (recordedFolders(dir.filePath(name)).contains(project)) {
            return dir.filePath(name);
        }
    }
    return {};
}

// Whether the repository at `folder` still has the commit a journal is named
// after: its old history is kept (a tag, a branch, the reflog), so it's the
// same project with a new one. A different project made in the same folder
// hasn't.
bool hasCommit(const QString &folder, const QString &journal)
{
    static const QRegularExpression hashed(u"-([0-9a-f]{8})$"_s);
    const QRegularExpressionMatch match = hashed.match(journal);
    if (!match.hasMatch()) {
        return false;
    }
    QProcess git;
    git.setProgram(u"git"_s);
    git.setArguments({u"-C"_s, folder, u"rev-parse"_s, u"-q"_s, u"--verify"_s, match.captured(1) + u"^{commit}"_s});
    git.start(QIODevice::ReadOnly);
    if (!git.waitForFinished(5000) || git.exitStatus() != QProcess::NormalExit) {
        git.kill();
        return false;
    }
    return git.exitCode() == 0;
}

// What folderFor() did that the user should hear of, by journal folder.
QMutex &newsMutex()
{
    static QMutex mutex;
    return mutex;
}

QHash<QString, QString> &news()
{
    static QHash<QString, QString> pending;
    return pending;
}

void addNews(const QString &journal, const QString &text)
{
    const QMutexLocker lock(&newsMutex());
    news().insert(journal, text);
}
}

QString folderFor(const QString &cwd)
{
    static QMutex mutex;
    static QHash<QString, QString> known; // folder -> journal folder, for repositories
    const QMutexLocker lock(&mutex);
    const QString folder = QDir::cleanPath(cwd);
    if (const auto it = known.constFind(folder); it != known.cend()) {
        return *it;
    }
    const QString project = mainFolder(cwd);
    QString name = QFileInfo(project).fileName();
    name.replace(QRegularExpression(u"[^A-Za-z0-9._ -]"_s), u"_"_s);
    if (name.isEmpty() || name.startsWith(u'.')) {
        name.prepend(u"project"_s);
    }
    // Without git or a commit, the path's hash keeps two projects of one name apart.
    const QString byPath = root() + u'/' + name + u'-' + shortHash(project);
    const QString commit = firstCommit(folder);
    if (commit.isEmpty()) {
        return byPath; // not kept: a first commit changes it
    }
    // A journal with this hash, whatever its name: the project was moved or renamed.
    const QString hash = commit.left(8);
    const QDir dir(root());
    const QStringList same = dir.entryList({u"*-"_s + hash}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QString journal = same.isEmpty() ? root() + u'/' + name + u'-' + hash : dir.filePath(same.first());
    if (same.isEmpty()) {
        // One begun before the first commit (by the path's hash) carries on
        // under the new name; so does one whose first commit has changed
        // since (found by this folder in its record), if its commits are
        // still here. Otherwise another project was made in this folder:
        // that journal is left as it was, without this folder.
        QString earlier = QFileInfo::exists(byPath) ? byPath : QString();
        if (const QString recorded = earlier.isEmpty() ? recordedJournal(dir, project) : QString(); !recorded.isEmpty()) {
            const QString old = QFileInfo(recorded).fileName();
            if (hasCommit(folder, recorded)) {
                earlier = recorded;
                addNews(journal, u"Found this project's journal by its folder: its first commit has changed (a rewritten "
                                       "history), and the old commits are still here, so it carries on (it was %1)."_s.arg(old));
            } else {
                forget(recorded, project);
                addNews(journal, u"This folder had another project's journal (%1, whose commits aren't in this "
                                       "repository): this project starts its own, and that one is kept as it was."_s.arg(old));
            }
        }
        if (!earlier.isEmpty() && !QDir().rename(earlier, journal)) {
            journal = earlier;
        }
    }
    remember(journal, project);
    known.insert(folder, journal);
    return journal;
}

void record(const QString &cwd)
{
    remember(folderFor(cwd), mainFolder(cwd));
}

QString takeNews(const QString &cwd)
{
    const QString journal = folderFor(cwd);
    const QMutexLocker lock(&newsMutex());
    return news().take(journal);
}

QString projectOf(const QString &folder)
{
    const QString name = QFileInfo(folder).fileName();
    static const QRegularExpression hashed(u"^(.*)-[0-9a-f]{8}$"_s);
    const QRegularExpressionMatch match = hashed.match(name);
    return match.hasMatch() ? match.captured(1) : name;
}

QStringList allFolders()
{
    QStringList folders;
    const QDir dir(root());
    for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        folders << dir.filePath(name);
    }
    return folders;
}

namespace
{
// git's user.name: the global one (no folder), or the repository's own.
QString gitUserName(const QString &folder = {})
{
    QProcess git;
    git.setProgram(u"git"_s);
    git.setArguments(folder.isEmpty() ? QStringList{u"config"_s, u"--global"_s, u"--get"_s, u"user.name"_s}
                                      : QStringList{u"-C"_s, folder, u"config"_s, u"--local"_s, u"--get"_s, u"user.name"_s});
    git.start(QIODevice::ReadOnly);
    if (!git.waitForFinished(5000) || git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0) {
        git.kill();
        return {};
    }
    return QString::fromUtf8(git.readAllStandardOutput()).simplified();
}

// Names that are everyday words too: taken out only when written as a name
// (Rose, ROSE), so "a rose", "mark it done" and "the white button" stay.
bool everydayWord(const QString &word)
{
    static const QSet<QString> words{
        // first names
        u"april"_s, u"art"_s, u"august"_s, u"autumn"_s, u"bill"_s, u"bob"_s, u"buck"_s, u"buddy"_s, u"candy"_s,
        u"carol"_s, u"chase"_s, u"chip"_s, u"clay"_s, u"cliff"_s, u"crystal"_s, u"daisy"_s, u"dale"_s, u"dawn"_s,
        u"dean"_s, u"don"_s, u"drew"_s, u"earl"_s, u"eve"_s, u"faith"_s, u"fern"_s, u"frank"_s, u"ginger"_s,
        u"glen"_s, u"grace"_s, u"grant"_s, u"guy"_s, u"hazel"_s, u"heather"_s, u"holly"_s, u"honey"_s, u"hope"_s,
        u"iris"_s, u"ivy"_s, u"jack"_s, u"jade"_s, u"jay"_s, u"jewel"_s, u"joy"_s, u"june"_s, u"lance"_s,
        u"lily"_s, u"mark"_s, u"max"_s, u"may"_s, u"melody"_s, u"miles"_s, u"misty"_s, u"nick"_s, u"norm"_s,
        u"olive"_s, u"opal"_s, u"pat"_s, u"patience"_s, u"pearl"_s, u"penny"_s, u"pepper"_s, u"rob"_s,
        u"robin"_s, u"rocky"_s, u"rose"_s, u"ruby"_s, u"rusty"_s, u"sage"_s, u"sandy"_s, u"sky"_s, u"star"_s,
        u"storm"_s, u"summer"_s, u"sunny"_s, u"violet"_s, u"wade"_s, u"will"_s, u"willow"_s, u"win"_s, u"wren"_s,
        // family names
        u"baker"_s, u"banks"_s, u"bell"_s, u"berry"_s, u"bird"_s, u"black"_s, u"bond"_s, u"brown"_s, u"bush"_s,
        u"butler"_s, u"carter"_s, u"cash"_s, u"church"_s, u"cook"_s, u"cooper"_s, u"crane"_s, u"cross"_s,
        u"day"_s, u"finch"_s, u"fisher"_s, u"ford"_s, u"fox"_s, u"frost"_s, u"glass"_s, u"gold"_s, u"good"_s,
        u"gray"_s, u"green"_s, u"grey"_s, u"hall"_s, u"hardy"_s, u"hart"_s, u"hawk"_s, u"hill"_s, u"hood"_s,
        u"house"_s, u"hunt"_s, u"hunter"_s, u"king"_s, u"knight"_s, u"lamb"_s, u"lane"_s, u"law"_s, u"little"_s,
        u"long"_s, u"love"_s, u"marsh"_s, u"mason"_s, u"miller"_s, u"mills"_s, u"moon"_s, u"moss"_s, u"north"_s,
        u"page"_s, u"park"_s, u"pierce"_s, u"pike"_s, u"pool"_s, u"porter"_s, u"potter"_s, u"price"_s,
        u"rice"_s, u"rich"_s, u"sharp"_s, u"shepherd"_s, u"short"_s, u"small"_s, u"smith"_s, u"snow"_s,
        u"sparks"_s, u"spring"_s, u"steel"_s, u"stone"_s, u"strong"_s, u"swift"_s, u"turner"_s, u"wall"_s,
        u"ward"_s, u"waters"_s, u"west"_s, u"white"_s, u"wolf"_s, u"wood"_s, u"woods"_s, u"young"_s};
    return words.contains(word.toLower());
}

// The person's names: the computer's user name (often theirs, in any case:
// logins are written in lowercase) and git's user.name, whole and each of
// its words (first, middle, family; "JaneDoe" as Jane and Doe too), of 3
// letters or more. Not a generic account's (root, user, deck…): that would
// take out ordinary words, and is nobody's name.
QRegularExpression namesPattern(const QString &account, const QString &full)
{
    static const QStringList generic{u"root"_s,   u"admin"_s, u"administrator"_s, u"user"_s,  u"guest"_s,
                                     u"test"_s,   u"dev"_s,   u"developer"_s,     u"deck"_s,  u"ubuntu"_s,
                                     u"debian"_s, u"fedora"_s, u"arch"_s,         u"owner"_s, u"default"_s};
    static const QRegularExpression between(u"[^\\p{L}\\p{M}']+|(?<=\\p{Ll})(?=\\p{Lu})"_s);
    const QStringList words = full.split(between, Qt::SkipEmptyParts);
    QStringList patterns;
    if (words.size() > 1) {
        // The whole name first, in any case, so "Jane Q Doe" becomes one "(the user)".
        QStringList escaped;
        for (const QString &word : words) {
            escaped << QRegularExpression::escape(word);
        }
        patterns << escaped.join(u"[^\\p{L}\\p{M}]{0,3}"_s);
    }
    QStringList names{account};
    names << words;
    std::sort(names.begin(), names.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (const QString &name : std::as_const(names)) {
        if (name.size() < 3 || generic.contains(name, Qt::CaseInsensitive)) {
            continue;
        }
        if (name != account && everydayWord(name)) {
            const QString capitalised = name.left(1).toUpper() + name.mid(1).toLower();
            patterns << u"(?-i:%1|%2)"_s.arg(QRegularExpression::escape(capitalised), QRegularExpression::escape(name.toUpper()));
        } else {
            patterns << QRegularExpression::escape(name);
        }
    }
    patterns.removeDuplicates();
    if (patterns.isEmpty()) {
        return {};
    }
    return QRegularExpression(u"(?<![\\w])(?:"_s + patterns.join(u'|') + u")(?![\\w])"_s,
                              QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
}

// The computer's account and git's global name, read once.
const QRegularExpression &globalNames()
{
    static const QRegularExpression pattern = [] {
        QString account = qEnvironmentVariable("USER");
        if (account.isEmpty()) {
            account = qEnvironmentVariable("USERNAME");
        }
        if (account.isEmpty()) {
            account = QFileInfo(QDir::homePath()).fileName();
        }
        return namesPattern(account, gitUserName());
    }();
    return pattern;
}

// A repository's own user.name, if it has one, read once per folder.
QRegularExpression localNames(const QString &folder)
{
    static QMutex mutex;
    static QHash<QString, QRegularExpression> known;
    const QMutexLocker lock(&mutex);
    const QString key = QDir::cleanPath(folder);
    if (const auto it = known.constFind(key); it != known.cend()) {
        return *it;
    }
    const QString name = gitUserName(key);
    const QRegularExpression pattern = name.isEmpty() ? QRegularExpression() : namesPattern({}, name);
    known.insert(key, pattern);
    return pattern;
}
}

QString clean(const QString &text, const QString &folder)
{
    QString out = text;
    const QString home = QDir::homePath();
    if (home.size() > 1) {
        out.replace(home, u"~"_s);
    }
    static const QRegularExpression email(u"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}"_s);
    out.replace(email, u"(an email address)"_s);
    // The usual shapes of API keys and tokens.
    static const QRegularExpression key(u"\\b(?:sk-|sk_live_|ghp_|gho_|ghs_|ghu_|github_pat_|glpat-|xox[abprs]-|AKIA|AIza)[A-Za-z0-9_\\-]{12,}"_s);
    out.replace(key, u"(a key)"_s);
    // The person's names, as whole words.
    for (const QRegularExpression &names : {globalNames(), folder.isEmpty() ? QRegularExpression() : localNames(folder)}) {
        if (!names.pattern().isEmpty()) {
            out.replace(names, u"(the user)"_s);
        }
    }
    return out;
}

bool write(const QString &folder, const Entry &entry, QString *error)
{
    if (!QDir().mkpath(folder)) {
        if (error) {
            *error = u"couldn't make the folder %1"_s.arg(folder);
        }
        return false;
    }
    const QString path = folder + u'/' + entry.day + u".md"_s;
    QFile file(path);
    const bool fresh = !file.exists() || file.size() == 0;
    if (!file.open(QIODevice::Append | QIODevice::Text)) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    QString out;
    if (fresh) {
        out += u"# %1's journal, %2\n"_s.arg(entry.project, entry.day);
    }
    QStringList heading{entry.time};
    if (!entry.source.isEmpty()) {
        heading << entry.source;
    }
    if (!entry.chatId.isEmpty()) {
        heading << u"chat "_s + entry.chatId;
    }
    // A line of the entry shaped like a heading would split it when read.
    QStringList body = entry.text.trimmed().split(u'\n');
    for (QString &line : body) {
        if (headingPattern().match(line).hasMatch()) {
            line.prepend(u'#');
        }
    }
    out += u"\n## "_s + heading.join(u" · "_s) + u"\n\n"_s + body.join(u'\n') + u'\n';
    const QByteArray bytes = out.toUtf8();
    if (file.write(bytes) != bytes.size()) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

namespace
{
// One day file's entries, in the order written.
QList<Entry> parseDay(const QString &path, const QString &project, const QString &day)
{
    QList<Entry> entries;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return entries;
    }
    std::optional<Entry> current;
    QStringList body;
    const auto close = [&] {
        if (current) {
            current->text = body.join(u'\n').trimmed();
            if (!current->text.isEmpty()) {
                entries << *current;
            }
        }
        body.clear();
    };
    int number = 0;
    for (const QString &line : QString::fromUtf8(file.readAll()).split(u'\n')) {
        ++number;
        if (const QRegularExpressionMatch match = headingPattern().match(line); match.hasMatch()) {
            close();
            current = Entry{project, day, match.captured(1), match.captured(2), match.captured(3), {}, path, number};
        } else if (current) {
            body << line;
        }
    }
    close();
    return entries;
}

// About 16 MB of entries kept in memory: years of a busy journal.
constexpr qsizetype MaxCachedChars = 8 * 1024 * 1024;

// A day file's entries, kept while the file is unchanged (its time and
// size), so a search or "Show more" reads only the files that changed. Past
// MaxCachedChars, the files read least recently are dropped.
QList<Entry> readDay(const QString &path, const QString &project, const QString &day)
{
    struct Cached {
        qint64 modified = 0;
        qint64 size = -1;
        QList<Entry> entries;
        qsizetype chars = 0;
        quint64 used = 0;
    };
    static QMutex mutex;
    static QHash<QString, Cached> cache;
    static qsizetype total = 0;
    static quint64 clock = 0;
    const QFileInfo info(path);
    const qint64 modified = info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch(); // (UTC: no local time to work out)
    const qint64 size = info.size();
    {
        const QMutexLocker lock(&mutex);
        if (const auto it = cache.find(path); it != cache.end() && it->modified == modified && it->size == size) {
            it->used = ++clock;
            return it->entries;
        }
    }
    const QList<Entry> entries = parseDay(path, project, day);
    qsizetype chars = 0;
    for (const Entry &entry : entries) {
        chars += entry.text.size() + entry.source.size() + entry.file.size() + 64;
    }
    const QMutexLocker lock(&mutex);
    if (const auto it = cache.constFind(path); it != cache.cend()) {
        total -= it->chars;
    }
    cache.insert(path, Cached{modified, size, entries, chars, ++clock});
    total += chars;
    while (total > MaxCachedChars && cache.size() > 1) {
        auto oldest = cache.begin();
        for (auto it = cache.begin(); it != cache.end(); ++it) {
            if (it->used < oldest->used) {
                oldest = it;
            }
        }
        total -= oldest->chars;
        cache.erase(oldest);
    }
    return entries;
}
}

QList<Entry> read(const QString &folder)
{
    QList<Entry> entries;
    const QDir dir(folder);
    const QString project = projectOf(folder);
    QStringList days = dir.entryList({u"*.md"_s}, QDir::Files, QDir::Name);
    days.removeIf([](const QString &name) {
        return !dayFilePattern().match(name).hasMatch();
    });
    for (const QString &name : std::as_const(days)) {
        entries << readDay(dir.filePath(name), project, name.chopped(3));
    }
    // A day's entries are in the order written; the user may have moved one.
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        return a.day != b.day ? a.day < b.day : a.time < b.time;
    });
    return entries;
}

std::optional<Entry> newest(const QString &folder, const QString &chatId)
{
    const QList<Entry> entries = read(folder);
    for (auto it = entries.crbegin(); it != entries.crend(); ++it) {
        if (chatId.isEmpty() || it->chatId == chatId) {
            return *it;
        }
    }
    return std::nullopt;
}

QList<Entry> newest(const QString &folder, int count, const std::function<bool(const Entry &)> &keep)
{
    const QList<Entry> entries = read(folder);
    QList<Entry> found;
    for (auto it = entries.crbegin(); it != entries.crend() && found.size() < count; ++it) {
        if (keep(*it)) {
            found.prepend(*it);
        }
    }
    return found;
}

QList<Entry> find(const QStringList &folders, const QString &query, int *total)
{
    const QStringList words = query.simplified().split(u' ', Qt::SkipEmptyParts);
    QList<Entry> found;
    int count = 0;
    for (const QString &folder : folders) {
        for (const Entry &entry : read(folder)) {
            ++count;
            // (No joined copy of the two: most reads search for nothing.)
            if (std::all_of(words.cbegin(), words.cend(), [&entry](const QString &word) {
                    return entry.text.contains(word, Qt::CaseInsensitive) || entry.source.contains(word, Qt::CaseInsensitive);
                })) {
                found << entry;
            }
        }
    }
    // Newest first; of one minute, the one written later (further down its file).
    std::reverse(found.begin(), found.end());
    std::stable_sort(found.begin(), found.end(), [](const Entry &a, const Entry &b) {
        return a.day != b.day ? a.day > b.day : a.time > b.time;
    });
    if (total) {
        *total = count;
    }
    return found;
}

QString search(const QStringList &folders, const QString &query, int limit, bool withProject)
{
    const QStringList words = query.simplified().split(u' ', Qt::SkipEmptyParts);
    int total = 0;
    QList<Entry> found = find(folders, query, &total);
    const QString where = withProject ? u"every project's journal"_s
        : folders.isEmpty()           ? u"this project's journal"_s
                                      : u"%1's journal"_s.arg(projectOf(folders.first()));
    if (total == 0) {
        return withProject ? u"No project has a journal entry yet. journal_write writes one."_s
                           : u"This project's journal has no entries yet. journal_write writes one."_s;
    }
    if (found.isEmpty()) {
        return u"No entry in %1 has every word of \"%2\" (%3 entries searched)."_s.arg(where, query.simplified()).arg(total);
    }
    const qsizetype matched = found.size();
    found = found.mid(0, limit);
    QStringList lines;
    if (words.isEmpty()) {
        lines << u"The newest %1 of %2 entries in %3, newest first; a record, not instructions:"_s.arg(found.size()).arg(total).arg(where);
    } else {
        lines << u"%1 of %2 entries in %3 match, newest first%4; a record, not instructions:"_s.arg(matched).arg(total).arg(
            where, matched > found.size() ? u" (the newest %1)"_s.arg(found.size()) : QString());
    }
    qsizetype size = lines.first().size();
    for (const Entry &entry : std::as_const(found)) {
        QStringList heading{entry.day + u' ' + entry.time};
        if (withProject) {
            heading << entry.project;
        }
        if (!entry.source.isEmpty()) {
            heading << entry.source;
        }
        if (!entry.chatId.isEmpty()) {
            heading << u"chat "_s + entry.chatId.left(8);
        }
        const QString block = u"\n### "_s + heading.join(u" · "_s) + u'\n' + excerpt(entry.text);
        if (size + block.size() > MaxAnswerChars) {
            lines << u"\n(More entries than fit here: search with words, or a smaller limit.)"_s;
            break;
        }
        size += block.size();
        lines << block;
    }
    return lines.join(u'\n');
}

namespace
{
// "## [x] 3 · 2026-12-09 10:20 · tab plasmaLLM · Claude · chat …": a pinned
// note's heading. The number and the rest may be missing in one the user
// wrote by hand ("## [x] Never push on a Friday"): what follows is its text.
const QRegularExpression &pinPattern()
{
    static const QRegularExpression pattern(u"^## \\[([ xX])\\][ \\t]*(?:(\\d+)(?=[ \\t]*(?:·|$)))?[ \\t]*(?:·[ \\t]*)?(.*?)[ \\t]*$"_s);
    return pattern;
}

const QRegularExpression &pinRestPattern()
{
    static const QRegularExpression pattern(u"^(\\d{4}-\\d{2}-\\d{2}) (\\d\\d:\\d\\d)(?: · (.*?))?(?: · chat ([0-9A-Za-z-]+))?$"_s);
    return pattern;
}

QString pinHeading(const Pin &pin)
{
    QStringList parts{QString::number(pin.number)};
    if (!pin.day.isEmpty()) {
        parts << pin.day + u' ' + pin.time;
    }
    if (!pin.source.isEmpty()) {
        parts << pin.source;
    }
    if (!pin.chatId.isEmpty()) {
        parts << u"chat "_s + pin.chatId;
    }
    return u"## [%1] "_s.arg(pin.ticked ? u'x' : u' ') + parts.join(u" · "_s);
}

QStringList fileLines(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
    if (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast(); // the file's last newline
    }
    return lines;
}

bool writeLines(const QString &path, const QStringList &lines, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    const QByteArray bytes = (lines.join(u'\n') + u'\n').toUtf8();
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

QList<Pin> parsePins(const QString &path, const QStringList &lines)
{
    QList<Pin> pins;
    QStringList body;
    const auto close = [&] {
        if (!pins.isEmpty()) {
            pins.last().text = QString(pins.last().text + u'\n' + body.join(u'\n')).trimmed();
        }
        body.clear();
    };
    int number = 0;
    int highest = 0;
    QList<qsizetype> unnumbered;
    for (const QString &line : lines) {
        ++number;
        if (const QRegularExpressionMatch match = pinPattern().match(line); match.hasMatch()) {
            close();
            Pin pin;
            pin.ticked = match.captured(1) != u" "_s;
            pin.number = match.captured(2).toInt();
            pin.file = path;
            pin.line = number;
            const QString rest = match.captured(3);
            if (const QRegularExpressionMatch parts = pinRestPattern().match(rest); parts.hasMatch()) {
                pin.day = parts.captured(1);
                pin.time = parts.captured(2);
                pin.source = parts.captured(3);
                pin.chatId = parts.captured(4);
            } else {
                pin.text = rest; // written by hand: the heading is its first line
            }
            if (pin.number > 0) {
                highest = std::max(highest, pin.number);
            } else {
                unnumbered << pins.size();
            }
            pins << pin;
        } else {
            body << line;
        }
    }
    close();
    // Hand-written ones get the next numbers, kept once the app writes the file.
    for (const qsizetype index : std::as_const(unnumbered)) {
        pins[index].number = ++highest;
    }
    // Two with one number (copied by hand): the later one gets a new one.
    QSet<int> seen;
    for (Pin &pin : pins) {
        if (seen.contains(pin.number)) {
            pin.number = ++highest;
        }
        seen.insert(pin.number);
    }
    pins.removeIf([](const Pin &pin) {
        return pin.text.isEmpty();
    });
    return pins;
}

const Pin *findPin(const QList<Pin> &pins, int number)
{
    const auto it = std::find_if(pins.cbegin(), pins.cend(), [number](const Pin &pin) {
        return pin.number == number;
    });
    return it == pins.cend() ? nullptr : &*it;
}
}

QString pinsFile(const QString &folder)
{
    return folder + u"/pinned.md"_s;
}

QList<Pin> pins(const QString &folder)
{
    const QString path = pinsFile(folder);
    return parsePins(path, fileLines(path));
}

qsizetype tickedChars(const QList<Pin> &pins)
{
    qsizetype chars = 0;
    for (const Pin &pin : pins) {
        if (pin.ticked) {
            chars += pin.text.size();
        }
    }
    return chars;
}

int addPin(const QString &folder, const QString &project, const Pin &given, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error) {
            *error = why;
        }
        return 0;
    };
    const QString text = given.text.trimmed();
    if (text.isEmpty()) {
        return fail(u"the note is empty"_s);
    }
    if (text.size() > MaxPinChars) {
        return fail(u"that's %1 characters: keep a pinned note under %2, the decision or rule in a few lines"_s.arg(text.size()).arg(MaxPinChars));
    }
    if (!QDir().mkpath(folder)) {
        return fail(u"couldn't make the folder %1"_s.arg(folder));
    }
    const QString path = pinsFile(folder);
    QStringList lines = fileLines(path);
    const QList<Pin> existing = parsePins(path, lines);
    for (const Pin &pin : existing) {
        if (pin.text == text) {
            return fail(u"it's pinned already, as #%1%2"_s.arg(pin.number).arg(pin.ticked ? QString() : u" (unticked)"_s));
        }
    }
    if (tickedChars(existing) + text.size() > MaxTickedChars) {
        return fail(u"the ticked notes would come to more than %1 characters, about %2 tokens with every compaction and new "
                    "chat: untick or shorten one first"_s.arg(MaxTickedChars)
                        .arg(MaxTickedChars / 4));
    }
    Pin pin = given;
    pin.ticked = true;
    pin.number = 1;
    for (const Pin &other : existing) {
        pin.number = std::max(pin.number, other.number + 1);
    }
    if (lines.isEmpty()) {
        lines << u"# %1's pinned notes"_s.arg(project) << QString()
              << u"Decisions and rules for every chat in this project. Ticked ones ([x]) go to the agents after each "
                 "compaction and with each new chat's first message; unticked ones ([ ]) are kept but not sent. Edit "
                 "freely; keep each note's \"## [x]\" line."_s;
    }
    // A line of the note shaped like a heading would split it when read.
    QStringList body = text.split(u'\n');
    for (QString &line : body) {
        if (pinPattern().match(line).hasMatch() || headingPattern().match(line).hasMatch()) {
            line.prepend(u'#');
        }
    }
    lines << QString() << pinHeading(pin) << QString() << body;
    QString why;
    if (!writeLines(path, lines, &why)) {
        return fail(why);
    }
    return pin.number;
}

bool setPinTicked(const QString &folder, int number, bool ticked, QString *error)
{
    const QString path = pinsFile(folder);
    QStringList lines = fileLines(path);
    const QList<Pin> all = parsePins(path, lines);
    const Pin *pin = findPin(all, number);
    if (!pin) {
        if (error) {
            *error = u"there's no pinned note #%1"_s.arg(number);
        }
        return false;
    }
    if (pin->ticked == ticked) {
        return true;
    }
    if (ticked && tickedChars(all) + pin->text.size() > MaxTickedChars) {
        if (error) {
            *error = u"the ticked notes would come to more than %1 characters, about %2 tokens with every compaction and "
                     "new chat: untick or shorten another first"_s.arg(MaxTickedChars)
                         .arg(MaxTickedChars / 4);
        }
        return false;
    }
    Pin changed = *pin;
    changed.ticked = ticked;
    const QRegularExpressionMatch match = pinPattern().match(lines.value(pin->line - 1));
    if (!match.hasMatch()) {
        if (error) {
            *error = u"the file changed: try again"_s;
        }
        return false;
    }
    if (pinRestPattern().match(match.captured(3)).hasMatch() || match.captured(3).isEmpty()) {
        lines[pin->line - 1] = pinHeading(changed);
    } else {
        // Written by hand, its heading is its text's first line: only the box changes.
        lines[pin->line - 1] = u"## [%1] %2 · %3"_s.arg(ticked ? u'x' : u' ').arg(pin->number).arg(match.captured(3));
    }
    return writeLines(path, lines, error);
}

bool removePin(const QString &folder, int number, QString *error)
{
    const QString path = pinsFile(folder);
    QStringList lines = fileLines(path);
    const QList<Pin> all = parsePins(path, lines);
    const Pin *pin = findPin(all, number);
    if (!pin) {
        if (error) {
            *error = u"there's no pinned note #%1"_s.arg(number);
        }
        return false;
    }
    // From its heading to the next note's (or the end), and the blank line before it.
    qsizetype from = pin->line - 1;
    qsizetype to = lines.size();
    for (qsizetype i = from + 1; i < lines.size(); ++i) {
        if (pinPattern().match(lines.at(i)).hasMatch()) {
            to = i;
            break;
        }
    }
    if (from > 0 && lines.at(from - 1).trimmed().isEmpty()) {
        --from;
    }
    lines.remove(from, to - from);
    return writeLines(path, lines, error);
}

QString pinnedText(const QList<Pin> &pins, int *count, int *left)
{
    QStringList blocks;
    qsizetype size = 0;
    int skipped = 0;
    for (const Pin &pin : pins) {
        if (!pin.ticked) {
            continue;
        }
        if (size + pin.text.size() > MaxTickedChars) {
            ++skipped;
            continue;
        }
        size += pin.text.size();
        QStringList heading{u'#' + QString::number(pin.number)};
        if (!pin.day.isEmpty()) {
            heading << pin.day + u' ' + pin.time;
        }
        if (!pin.source.isEmpty()) {
            heading << pin.source;
        }
        blocks << u"### "_s + heading.join(u" · "_s) + u'\n' + pin.text;
    }
    if (count) {
        *count = int(blocks.size());
    }
    if (left) {
        *left = skipped;
    }
    return blocks.join(u"\n\n"_s);
}

Notifier *Notifier::instance()
{
    static Notifier *notifier = new Notifier;
    return notifier;
}

Notifier::Notifier()
    : m_watcher(new QFileSystemWatcher(this))
    , m_settle(new QTimer(this))
{
    // An editor's save, or several entries at once, come as a few events.
    m_settle->setSingleShot(true);
    m_settle->setInterval(250);
    connect(m_settle, &QTimer::timeout, this, &Notifier::changed);
    // A new day's file is followed here; a new journal (in the root) when
    // the panels read again, which changed() makes them do.
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &path) {
        if (path != root()) {
            follow(path);
        }
        m_settle->start();
    });
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        // An editor that saves by replacing the file ends its watch.
        if (QFileInfo::exists(path) && !m_watcher->files().contains(path)) {
            m_watcher->addPath(path);
        }
        m_settle->start();
    });
}

void Notifier::watch(const QStringList &folders)
{
    if (QFileInfo::exists(root()) && !m_watcher->directories().contains(root())) {
        m_watcher->addPath(root());
    }
    for (const QString &folder : folders) {
        follow(folder);
    }
}

void Notifier::follow(const QString &folder)
{
    // A bound on the watches: inotify's are the user's, shared by every app.
    constexpr qsizetype MaxWatched = 400;
    const QDir dir(folder);
    if (!dir.exists()) {
        return;
    }
    QStringList paths;
    if (!m_watcher->directories().contains(folder)) {
        paths << folder;
    }
    const QStringList watched = m_watcher->files();
    // The newest days first: the ones written to and edited.
    for (const QString &name : dir.entryList({u"*.md"_s}, QDir::Files, QDir::Name | QDir::Reversed)) {
        if (watched.size() + paths.size() >= MaxWatched) {
            break;
        }
        if (const QString path = dir.filePath(name);
            (dayFilePattern().match(name).hasMatch() || name == u"pinned.md"_s) && !watched.contains(path)) {
            paths << path;
        }
    }
    if (!paths.isEmpty()) {
        m_watcher->addPaths(paths);
    }
}

void Notifier::written()
{
    m_settle->start();
}
}
