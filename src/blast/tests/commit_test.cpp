// Tests of blast_radius since a git commit (blast.h, docs/blast-radius.md,
// slice 4): small git repositories made in a temporary folder, changed after
// their commits, and checked against them. They need git, and run it.

#include "blast.h"

#include "check.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

using namespace Qt::StringLiterals;

namespace
{

// A git repository of its own, deleted with it. Its git ignores the user's
// own settings (hooks, signing), so its commits are made the same way
// everywhere; the check itself runs git as the app would.
struct Repo {
    QTemporaryDir dir;

    QString root() const
    {
        return dir.path();
    }

    // Runs git in `folder` (from the repository, or itself if empty).
    bool git(const QStringList &arguments, const QString &folder = QString()) const
    {
        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"GIT_CONFIG_GLOBAL"_s, u"/dev/null"_s);
        environment.insert(u"GIT_CONFIG_NOSYSTEM"_s, u"1"_s);
        process.setProcessEnvironment(environment);
        process.start(u"git"_s, QStringList{u"-C"_s, QDir(root()).filePath(folder), u"-c"_s, u"user.name=Test"_s, u"-c"_s, u"user.email=test@example.invalid"_s,
                                            u"-c"_s, u"commit.gpgsign=false"_s}
                                    + arguments);
        return process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    }

    bool init() const
    {
        return git({u"init"_s, u"-q"_s, u"-b"_s, u"main"_s});
    }

    void write(const QString &rel, const QString &text) const
    {
        const QString path = QDir(root()).filePath(rel);
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(text.toUtf8());
        }
    }

    void remove(const QString &rel) const
    {
        QFile::remove(QDir(root()).filePath(rel));
    }

    bool commit(const QString &message) const
    {
        return git({u"add"_s, u"-A"_s}) && git({u"commit"_s, u"-q"_s, u"-m"_s, message});
    }

    // blast_radius since `ref`, for the project in `folder` (or all of it).
    Blast::Report since(const QString &ref, const QString &folder = QString()) const
    {
        const QString project = QDir(root()).filePath(folder);
        return Blast::checkSince(project, ref, CodeMap::build(project));
    }

    // The commit's short hash.
    QString hashOf(const QString &ref) const
    {
        QProcess process;
        process.start(u"git"_s, {u"-C"_s, root(), u"rev-parse"_s, u"--short=7"_s, ref});
        process.waitForFinished(30000);
        return QString::fromLatin1(process.readAllStandardOutput()).trimmed();
    }
};

QStringList findingsOf(const Blast::Report &report)
{
    QStringList lines;
    for (const Blast::Finding &finding : report.findings) {
        lines.append(finding.text());
    }
    return lines;
}

const QString Lib = u"pub fn first() {}\n\npub fn alpha() -> i32 {\n    1\n}\n\npub fn last() {}\n"_s;
const QString Main = u"fn main() {\n    let a = alpha();\n    first();\n    last();\n}\n"_s;
const QString LibWithoutAlpha = u"pub fn first() {}\n\npub fn last() {}\n"_s;

}

TEST(since_a_commit_finds_what_the_changes_not_committed_broke)
{
    Repo repo;
    CHECK(repo.init());
    repo.write(u"src/lib.rs"_s, Lib);
    repo.write(u"src/main.rs"_s, Main);
    CHECK(repo.commit(u"one"_s));
    repo.write(u"src/lib.rs"_s, LibWithoutAlpha);

    const Blast::Report report = repo.since(u"HEAD"_s);
    const QString head = repo.hashOf(u"HEAD"_s);
    CHECK_EQ(report.error, QString());
    CHECK_EQ(report.since, QString(u"HEAD ("_s + head + u')'));
    CHECK_EQ(report.changed, QStringList{u"src/lib.rs"_s});
    CHECK_EQ(findingsOf(report), QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (by name)"_s});
    CHECK(report.text().startsWith(QString(u"blast radius has found, since HEAD ("_s + head + u"):\n"_s)));
}

TEST(since_a_commit_counts_what_was_committed_and_staged_since)
{
    Repo repo;
    CHECK(repo.init());
    repo.write(u"src/lib.rs"_s, Lib);
    repo.write(u"src/main.rs"_s, Main);
    CHECK(repo.commit(u"one"_s));
    repo.write(u"src/lib.rs"_s, LibWithoutAlpha);
    CHECK(repo.commit(u"two"_s));

    // Committed since HEAD~1, so HEAD itself has nothing new.
    CHECK_EQ(findingsOf(repo.since(u"HEAD~1"_s)).size(), 1);
    const Blast::Report sinceHead = repo.since(u"HEAD"_s);
    CHECK(sinceHead.changed.isEmpty());
    CHECK_EQ(sinceHead.text(), QString(u"No code changed since HEAD ("_s + repo.hashOf(u"HEAD"_s) + u")."_s));

    // Staged but not committed counts too: the files are read as they are.
    repo.write(u"src/main.rs"_s, u"fn main() {\n    first();\n    gone();\n}\n"_s);
    repo.write(u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn gone() {}\n"_s);
    CHECK(repo.commit(u"three"_s));
    repo.write(u"src/lib.rs"_s, u"pub fn first() {}\n"_s);
    CHECK(repo.git({u"add"_s, u"src/lib.rs"_s}));
    CHECK_EQ(findingsOf(repo.since(u"HEAD"_s)), QStringList{u"src/main.rs > gone > 3 - gone() was removed from src/lib.rs; still called here (by name)"_s});
}

TEST(since_a_commit_puts_back_deleted_files_and_leaves_out_added_ones)
{
    Repo repo;
    CHECK(repo.init());
    repo.write(u"web/store.js"_s, u"export function save(item) {\n  return item;\n}\n"_s);
    repo.write(u"web/app.js"_s, u"import { save } from './store.js';\n\nsave(1);\n"_s);
    repo.write(u"web/keep.js"_s, u"export function keep() {}\n"_s);
    repo.write(u"web/user.js"_s, u"import { keep } from './keep.js';\n\nkeep();\n"_s);
    CHECK(repo.commit(u"one"_s));
    repo.remove(u"web/store.js"_s);
    // keep() moved to a new file, not yet added to git: not removed.
    repo.write(u"web/keep.js"_s, u"export const nothing = 0;\n"_s);
    repo.write(u"web/parts/keep.js"_s, u"export function keep() {}\n"_s);

    const Blast::Report report = repo.since(u"HEAD"_s);
    CHECK_EQ(report.changed, (QStringList{u"web/keep.js"_s, u"web/parts/keep.js"_s, u"web/store.js"_s}));
    const QStringList found = findingsOf(report);
    CHECK(found.contains(u"web/app.js > ./store.js > 1 - imports web/store.js, which was deleted (by name)"_s));
    CHECK(!found.join(u'\n').contains(u"keep"_s));
}

TEST(since_a_commit_leaves_out_what_the_map_would_not_read)
{
    Repo repo;
    CHECK(repo.init());
    // A squeezed library, which the map never reads, deleted since: its
    // import led nowhere before as now, so it isn't a finding.
    repo.write(u"web/lib.min.js"_s, u"export function w(a){return a}\n"_s);
    repo.write(u"web/app.js"_s, u"import { w } from './lib.min.js';\n\nw(1);\n"_s);
    // A file still on the disk but no longer tracked, and ignored: the map
    // doesn't read it now, so it isn't taken for deleted.
    repo.write(u"web/local.js"_s, u"export function local() {}\n"_s);
    repo.write(u"web/user.js"_s, u"import { local } from './local.js';\n\nlocal();\n"_s);
    // A link, which the map doesn't follow (it may lead out of the
    // project), deleted since.
    repo.write(u"web/real.js"_s, u"export function real() {}\n"_s);
    CHECK(QFile::link(u"real.js"_s, QDir(repo.root()).filePath(u"web/link.js"_s)));
    repo.write(u"web/linked.js"_s, u"import { real } from './link.js';\n\nreal();\n"_s);
    CHECK(repo.commit(u"one"_s));
    repo.remove(u"web/link.js"_s);
    repo.remove(u"web/lib.min.js"_s);
    CHECK(repo.git({u"rm"_s, u"-q"_s, u"--cached"_s, u"web/local.js"_s}));
    repo.write(u".gitignore"_s, u"web/local.js\n"_s);

    const Blast::Report report = repo.since(u"HEAD"_s);
    CHECK_EQ(report.error, QString());
    CHECK(report.findings.isEmpty());
}

TEST(since_a_commit_in_a_project_inside_the_repository)
{
    Repo repo;
    CHECK(repo.init());
    repo.write(u"app/src/lib.rs"_s, Lib);
    repo.write(u"app/src/main.rs"_s, Main);
    repo.write(u"other/use.rs"_s, u"fn other() {\n    alpha();\n}\n"_s);
    CHECK(repo.commit(u"one"_s));
    repo.write(u"app/src/lib.rs"_s, LibWithoutAlpha);

    // Paths from the project folder, and nothing outside it.
    const Blast::Report report = repo.since(u"HEAD"_s, u"app"_s);
    CHECK_EQ(report.changed, QStringList{u"src/lib.rs"_s});
    CHECK_EQ(findingsOf(report), QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (by name)"_s});
}

TEST(since_a_commit_named_by_its_hash_or_a_branch)
{
    Repo repo;
    CHECK(repo.init());
    repo.write(u"src/lib.rs"_s, Lib);
    repo.write(u"src/main.rs"_s, Main);
    CHECK(repo.commit(u"one"_s));
    repo.write(u"src/lib.rs"_s, LibWithoutAlpha);
    const QString hash = repo.hashOf(u"HEAD"_s);

    CHECK_EQ(repo.since(hash).since, hash);
    CHECK_EQ(repo.since(u" main "_s).since, QString(u"main ("_s + hash + u')'));
    CHECK(repo.since(hash).text().startsWith(QString(u"blast radius has found, since "_s + hash + u":"_s)));
}

TEST(since_a_commit_says_why_it_cannot)
{
    Repo repo;
    repo.write(u"src/main.rs"_s, Main);
    // Not a repository (the temporary folder is outside any).
    Blast::Report report = repo.since(u"HEAD"_s);
    CHECK_EQ(report.text(), u"The project folder isn't in a git repository, so there's no commit to compare with."_s);

    CHECK(repo.init());
    // No commit yet.
    CHECK_EQ(repo.since(u"HEAD"_s).text(), u"There's no commit \"HEAD\" in this repository."_s);
    CHECK(repo.commit(u"one"_s));
    CHECK_EQ(repo.since(u"nope"_s).text(), u"There's no commit \"nope\" in this repository."_s);
    // Not handed to git as an option, nor anything with spaces.
    CHECK_EQ(repo.since(u"--output=x"_s).text(), u"\"--output=x\" isn't a commit's name: give one like HEAD, HEAD~3, a branch or a hash."_s);
    CHECK(repo.since(u"HEAD main"_s).text().startsWith(u"\"HEAD main\" isn't a commit's name"_s));
    CHECK(!QFileInfo::exists(QDir(repo.root()).filePath(u"x"_s)));
    // And with nothing found, it says so, and since when.
    repo.write(u"src/main.rs"_s, u"fn main() {}\n"_s);
    CHECK_EQ(repo.since(u"HEAD"_s).text(), QString(u"No issues found for blast radius since HEAD ("_s + repo.hashOf(u"HEAD"_s) + u')'));
}

// The docs as they were at the commit come from git: a line written since
// is the change's own, and so is a doc added since. Not in Kognit.
TEST(since_a_commit_reads_the_docs_as_they_were)
{
    Repo repo;
    CHECK(repo.init());
    repo.write(u"src/lib.rs"_s, Lib);
    repo.write(u"src/main.rs"_s, u"fn main() {\n    first();\n}\n"_s);
    repo.write(u"README.md"_s, u"Call `alpha()`.\n"_s);
    repo.write(u"docs/same.md"_s, u"`alpha()` here too.\n"_s);
    CHECK(repo.commit(u"one"_s));
    repo.write(u"src/lib.rs"_s, LibWithoutAlpha);
    repo.write(u"README.md"_s, u"Call `alpha()`.\nA line since, naming `alpha()`.\n"_s);
    repo.write(u"docs/new.md"_s, u"`alpha()` is gone.\n"_s);
    CHECK_EQ(findingsOf(repo.since(u"HEAD"_s)), (QStringList{
                                                   u"README.md > alpha > 1 - alpha() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                                   u"docs/same.md > alpha > 1 - alpha() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                               }));
}
