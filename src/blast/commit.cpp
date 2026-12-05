// blast_radius since a git commit (docs/blast-radius.md, slice 4): the
// project's map as it was at a commit, so the check can compare the project
// as it is with it. See blast.h.
//
// Only the files that differ are read from git: `git diff` names them, and
// `git cat-file --batch` hands over their old text in one go. Everything else
// is taken from the map of the project as it is, which has read it already.

#include "blast.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Blast
{

namespace
{

// How long one git command may take.
constexpr int GitWaitMs = 30000;

// What a git command gave.
struct GitRun {
    // Started and ended by itself, whatever its exit code.
    bool ran = false;
    int exitCode = -1;
    QByteArray out;
};

// Runs `git -C root <arguments>`, with `input` on its standard input, and
// waits for it.
GitRun git(const QString &root, const QStringList &arguments, const QByteArray &input = {})
{
    GitRun run;
    QProcess process;
    // Without the optional locks, git doesn't write the index as it reads
    // it (`git diff` refreshes it), so a commit the user makes meanwhile
    // can't fail on git's lock.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"GIT_OPTIONAL_LOCKS"_s, u"0"_s);
    process.setProcessEnvironment(environment);
    process.start(u"git"_s, QStringList{u"-C"_s, root} + arguments);
    if (!process.waitForStarted(GitWaitMs)) {
        return run; // no git here
    }
    if (!input.isEmpty()) {
        process.write(input); // buffered: waitForFinished passes it on as git reads
    }
    process.closeWriteChannel();
    if (!process.waitForFinished(GitWaitMs) || process.exitStatus() != QProcess::NormalExit) {
        process.kill();
        process.waitForFinished(1000);
        return run;
    }
    run.ran = true;
    run.exitCode = process.exitCode();
    run.out = process.readAllStandardOutput();
    return run;
}

// Whether `ref` can be handed to git as a commit's name: not an option
// (`--output=…`), and no spaces or control characters.
bool fineRef(const QString &ref)
{
    if (ref.isEmpty() || ref.size() > 200 || ref.startsWith(u'-')) {
        return false;
    }
    return std::none_of(ref.cbegin(), ref.cend(), [](QChar c) {
        return c.isSpace() || c.category() == QChar::Other_Control;
    });
}

// The parts of git's NUL-separated output, the empty one after the last NUL
// left out.
QList<QByteArray> nulSeparated(const QByteArray &out)
{
    QList<QByteArray> parts = out.split('\0');
    parts.removeAll(QByteArray());
    return parts;
}

// The contents of each blob in `blobs` (their hashes), from one `git cat-file
// --batch`: for each, "<hash> blob <size>\n<contents>\n", or "<hash>
// missing\n". False if git couldn't be run.
bool readBlobs(const QString &root, const QList<QByteArray> &blobs, QHash<QByteArray, QByteArray> *contents)
{
    if (blobs.isEmpty()) {
        return true;
    }
    QByteArray asked;
    for (const QByteArray &blob : blobs) {
        asked += blob + '\n';
    }
    const GitRun run = git(root, {u"cat-file"_s, u"--batch"_s}, asked);
    if (!run.ran || run.exitCode != 0) {
        return false;
    }
    const QByteArray &out = run.out;
    qsizetype at = 0;
    while (at < out.size()) {
        const qsizetype lineEnd = out.indexOf('\n', at);
        if (lineEnd < 0) {
            break;
        }
        const QList<QByteArray> head = out.mid(at, lineEnd - at).split(' ');
        at = lineEnd + 1;
        if (head.size() != 3) {
            continue; // "<hash> missing"
        }
        bool ok = false;
        const qsizetype size = head.at(2).toLongLong(&ok);
        if (!ok || size < 0 || at + size > out.size()) {
            break;
        }
        contents->insert(head.at(0), out.mid(at, size));
        at += size + 1; // the contents, and the "\n" after them
    }
    return true;
}

} // namespace

AtCommit mapAtCommit(const QString &root, const QString &ref, const CodeMap &now)
{
    AtCommit at;
    const QString name = ref.trimmed();
    if (!fineRef(name)) {
        at.error = u"\"%1\" isn't a commit's name: give one like HEAD, HEAD~3, a branch or a hash."_s.arg(ref);
        return at;
    }
    const GitRun inRepository = git(root, {u"rev-parse"_s, u"--show-prefix"_s});
    if (!inRepository.ran) {
        at.error = u"git couldn't be run here, so there's no commit to compare with."_s;
        return at;
    }
    if (inRepository.exitCode != 0) {
        at.error = u"The project folder isn't in a git repository, so there's no commit to compare with."_s;
        return at;
    }
    const GitRun commit = git(root, {u"rev-parse"_s, u"--verify"_s, u"--quiet"_s, QString(name + u"^{commit}"_s)});
    if (!commit.ran || commit.exitCode != 0) {
        at.error = u"There's no commit \"%1\" in this repository."_s.arg(name);
        return at;
    }
    at.hash = QString::fromLatin1(commit.out).trimmed();

    // The commit's files under the project folder, by their path from it:
    // "100644 blob 3b18e5…\tsrc/main.rs". Plain files only, as the map
    // reads: not links, not submodules.
    const GitRun tree = git(root, {u"ls-tree"_s, u"-r"_s, u"-z"_s, at.hash});
    // What differs now, committed since, staged or not, by its path from
    // the project folder. A file renamed is one deleted and one added.
    const GitRun diff = git(root, {u"diff"_s, u"--relative"_s, u"--no-renames"_s, u"--no-ext-diff"_s, u"--ignore-submodules"_s, u"--name-only"_s,
                                   u"-z"_s, at.hash, u"--"_s});
    if (!tree.ran || tree.exitCode != 0 || !diff.ran || diff.exitCode != 0) {
        at.error = u"git couldn't list the files of commit %1."_s.arg(at.hash.left(7));
        return at;
    }
    QHash<QString, QByteArray> blobOf;
    for (const QByteArray &entry : nulSeparated(tree.out)) {
        const qsizetype tab = entry.indexOf('\t');
        const QList<QByteArray> head = entry.left(tab).split(' ');
        if (tab > 0 && head.size() == 3 && head.at(1) == "blob" && (head.at(0) == "100644" || head.at(0) == "100755")) {
            blobOf.insert(QString::fromUtf8(entry.mid(tab + 1)), head.at(2));
        }
    }
    QSet<QString> changed;
    for (const QByteArray &path : nulSeparated(diff.out)) {
        changed.insert(QString::fromUtf8(path));
    }

    // The files the commit's map has: `now`'s that were there then, in its
    // order, and then those deleted since, sorted. Those in `changed` (the
    // deleted ones too) are read from git.
    QStringList rels;
    const QStringList nowFiles = now.files();
    for (const QString &rel : nowFiles) {
        if (blobOf.contains(rel)) { // else added since
            rels.append(rel);
        }
    }
    const QSet<QString> nowHas(nowFiles.cbegin(), nowFiles.cend());
    QStringList deleted;
    const QDir folder(root);
    for (auto it = blobOf.cbegin(); it != blobOf.cend(); ++it) {
        // Still on the disk, a file the map leaves out now (too big, or no
        // longer tracked and ignored) would look deleted.
        if (!nowHas.contains(it.key()) && changed.contains(it.key()) && CodeMap::reads(it.key()) && !QFileInfo::exists(folder.filePath(it.key()))) {
            deleted.append(it.key());
        }
    }
    deleted.sort();
    rels += deleted;
    // And its Markdown, for the docs that still name what's gone: now's that
    // were there then. (A doc added since is all new; one deleted since
    // names nothing now.)
    for (const QString &rel : now.docs()) {
        if (blobOf.contains(rel)) {
            rels.append(rel);
        }
    }

    QList<QByteArray> wanted;
    QSet<QByteArray> asked;
    for (const QString &rel : std::as_const(rels)) {
        if (changed.contains(rel)) {
            const QByteArray blob = blobOf.value(rel);
            if (!asked.contains(blob)) {
                asked.insert(blob);
                wanted.append(blob);
            }
        }
    }
    QHash<QByteArray, QByteArray> contents;
    if (!readBlobs(root, wanted, &contents)) {
        at.error = u"git couldn't read the files of commit %1."_s.arg(at.hash.left(7));
        return at;
    }
    QList<std::pair<QString, QString>> files;
    files.reserve(rels.size());
    for (const QString &rel : std::as_const(rels)) {
        const bool doc = CodeMap::readsDoc(rel);
        if (!changed.contains(rel)) {
            files.append({rel, doc ? now.docText(rel) : now.text(rel)});
        } else if (const auto it = contents.constFind(blobOf.value(rel)); it != contents.cend()) {
            // Left out if the map wouldn't have read it then.
            if (const std::optional<QString> old = doc ? CodeMap::readableDoc(rel, *it) : CodeMap::readable(rel, *it)) {
                files.append({rel, *old});
            }
        }
    }
    at.map = CodeMap::of(files);
    return at;
}

Report checkSince(const QString &root, const QString &ref, const CodeMap &now)
{
    const AtCommit at = mapAtCommit(root, ref, now);
    Report report;
    if (!at.map) {
        report.error = at.error;
        return report;
    }
    report = check(*at.map, now);
    // "HEAD (2c63989)", but a hash given is named only by itself.
    const QString name = ref.trimmed();
    const QString shortHash = at.hash.left(7);
    const bool isHash = name.size() >= 4 && at.hash.startsWith(name.toLower());
    report.since = isHash ? shortHash : QString(name + u" ("_s + shortHash + u')');
    return report;
}

}
