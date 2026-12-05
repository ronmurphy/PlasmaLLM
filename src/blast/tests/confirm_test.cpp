// Tests of blast_radius checked by a language server (confirm.h,
// docs/blast-radius.md, slice 2), against src/lsp's fake server playing
// rust-analyzer: what it confirms, what it shows to be fine, and its limits.

#include "confirm.h"

#include "check.h"
#include "manager.h"
#include "wait.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <memory>

using namespace Qt::StringLiterals;
using Lsp::Manager;

namespace
{

// The fake as rust-analyzer (or the server `which` names), and no other
// server, for the test's length.
struct FakeRust {
    static constexpr const char *names[] = {"PLASMALLM_LSP_CLANGD", "PLASMALLM_LSP_RUST_ANALYZER", "PLASMALLM_LSP_QMLLS", "PLASMALLM_LSP_GODOT_PORT"};
    explicit FakeRust(const QStringList &extra = {}, const char *which = "PLASMALLM_LSP_RUST_ANALYZER")
    {
        for (const char *name : names) {
            qputenv(name, QByteArray());
        }
        QStringList quoted;
        for (const QString &part : QStringList{Wait::python()} + Wait::fakeArguments(extra)) {
            quoted.append(QString(u'"' + part + u'"'));
        }
        qputenv(which, quoted.join(u' ').toUtf8());
    }
    ~FakeRust()
    {
        for (const char *name : names) {
            qunsetenv(name);
        }
    }
};

Lsp::Timing quick()
{
    Lsp::Timing timing;
    timing.earliestReadyMs = 150;
    timing.settleMs = 80;
    timing.startTimeoutMs = 800;
    timing.idleMs = 5000;
    timing.shutdownMs = 300;
    timing.exitMs = 300;
    timing.crashWindowMs = 1500;
    timing.readyWaitMs = 2000;
    timing.answerWaitMs = 1500;
    return timing;
}

using Sources = QList<std::pair<QString, QString>>;

// A project on disk as it is after the turn, and the report by name.
struct Turn {
    QTemporaryDir dir;
    QString library; // outside the project, for --library

    Turn()
    {
        QDir(dir.path()).mkpath(u"project"_s);
        QDir(dir.path()).mkpath(u"library"_s);
        library = dir.filePath(u"library"_s);
    }
    QString root() const
    {
        return dir.filePath(u"project"_s);
    }
    void write(const QString &path, const QString &text) const
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(text.toUtf8());
    }
    Blast::Report report(const Sources &before, const Sources &after) const
    {
        for (const auto &[rel, text] : after) {
            write(QDir(root()).filePath(rel), text);
        }
        return Blast::check(CodeMap::of(before), CodeMap::of(after));
    }
};

// Starts the manager's rust-analyzer with a question, as an agent's would.
void start(Manager &manager, const QString &rel, int line, const QString &name)
{
    bool answered = false;
    manager.definition(rel, line, name, 0, [&](Manager::Status, const QString &) {
        answered = true;
    });
    CHECK(Wait::until([&] { return answered; }));
}

struct Checked {
    int calls = 0;
    Blast::Report report;
};

// confirm(), waited for.
Checked confirmed(const Blast::Report &report, Manager *manager, const Blast::ServerCheck &options = Blast::ServerCheck(), int waitMs = 8000)
{
    auto got = std::make_shared<Checked>();
    Blast::confirm(report, manager, [got](const Blast::Report &checked) {
        ++got->calls;
        got->report = checked;
    }, options);
    CHECK_EQ(got->calls, 0); // never before it returns
    CHECK(Wait::until([&] { return got->calls > 0; }, waitMs));
    return *got;
}

QStringList findingsOf(const Blast::Report &report)
{
    QStringList lines;
    for (const Blast::Finding &finding : report.findings) {
        lines.append(finding.text());
    }
    return lines;
}

const Sources rustBefore{
    {u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn alpha() -> i32 {\n    1\n}\n\npub fn add(a: i32, b: i32) -> i32 {\n    a + b\n}\n"_s},
    {u"src/main.rs"_s, u"fn main() {\n    let a = alpha();\n    first();\n    let s = add(1, 2);\n}\n"_s},
};
const Sources rustAfter{
    {u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn add(a: i32, b: i32, c: i32) -> i32 {\n    a + b + c\n}\n"_s},
    {u"src/main.rs"_s, u"fn main() {\n    let a = alpha();\n    first();\n    let s = add(1, 2);\n}\n"_s},
};

}

TEST(a_server_confirms_what_it_can_and_the_line_says_so)
{
    const FakeRust env;
    Turn turn;
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    CHECK_EQ(findingsOf(byName), (QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (by name)"_s,
                                              u"src/main.rs > add > 4 - add() takes 3 arguments now; given 2 (by name)"_s}));
    Manager manager(turn.root(), quick());
    start(manager, u"src/main.rs"_s, 3, u"first"_s);
    const Checked checked = confirmed(byName, &manager);
    CHECK_EQ(checked.calls, 1);
    // `alpha` has no definition left; `add(1, 2)` is a call of the add
    // that now takes 3.
    CHECK_EQ(findingsOf(checked.report),
             (QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (rust-analyzer)"_s,
                          u"src/main.rs > add > 4 - add() takes 3 arguments now; given 2 (rust-analyzer)"_s}));
    CHECK_EQ(checked.report.cleared, 0);
    CHECK(!checked.report.text().contains(u"fine"_s));
}

TEST(what_only_a_run_shows_is_not_asked_about)
{
    const FakeRust env;
    Turn turn;
    Blast::Report byName = turn.report(rustBefore, rustAfter);
    CHECK(byName.findings.size() == 2);
    // As a name in a string Godot calls is: no server reads it for names.
    byName.findings[0].atRunTime = true;
    Manager manager(turn.root(), quick());
    start(manager, u"src/main.rs"_s, 3, u"first"_s);
    // One question, and it goes past the first finding to the second.
    Blast::ServerCheck one;
    one.maxQuestions = 1;
    CHECK_EQ(findingsOf(confirmed(byName, &manager, one).report),
             (QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (by name)"_s,
                          u"src/main.rs > add > 4 - add() takes 3 arguments now; given 2 (rust-analyzer)"_s}));
}

TEST(the_server_hears_of_the_changes_before_it_is_asked)
{
    const FakeRust env;
    Turn turn;
    // lib.rs shown to the server as it was at the turn's start.
    for (const auto &[rel, text] : rustBefore) {
        turn.write(QDir(turn.root()).filePath(rel), text);
    }
    Manager manager(turn.root(), quick());
    start(manager, u"src/lib.rs"_s, 1, u"first"_s);
    // The turn's edits, which the server hasn't heard of: without being
    // told, it would still find alpha in the lib.rs it was shown.
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    const Checked checked = confirmed(byName, &manager);
    CHECK(findingsOf(checked.report).value(0).endsWith(u"(rust-analyzer)"_s));
}

TEST(a_use_the_server_finds_defined_elsewhere_is_left_out)
{
    Turn turn;
    // Rust's own `alpha`, as far as the fake knows: outside the project.
    turn.write(QDir(turn.library).filePath(u"std.rs"_s), u"pub fn alpha() -> i32 {\n    0\n}\n"_s);
    const FakeRust env({u"--library"_s, turn.library});
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    Manager manager(turn.root(), quick());
    start(manager, u"src/main.rs"_s, 3, u"first"_s);
    const Checked checked = confirmed(byName, &manager);
    CHECK_EQ(findingsOf(checked.report), QStringList{u"src/main.rs > add > 4 - add() takes 3 arguments now; given 2 (rust-analyzer)"_s});
    CHECK_EQ(checked.report.cleared, 1);
    CHECK_EQ(checked.report.clearedBy, QStringList{u"rust-analyzer"_s});
    CHECK(checked.report.text().contains(u"\n(rust-analyzer showed 1 more was fine.)\n"_s));

    // Inside the project, on a line that still names it (one the code map
    // doesn't read as a definition): left out too, and so is that line's
    // own "use", which the server says is the definition.
    Turn inside;
    const FakeRust plain;
    Sources after = rustAfter;
    after.append({u"src/gen.rs"_s, u"macro_rules! make { () => { fn alpha() -> i32 { 2 } } }\n"_s});
    const Blast::Report again = inside.report(rustBefore, after);
    Manager second(inside.root(), quick());
    start(second, u"src/main.rs"_s, 3, u"first"_s);
    const Checked made = confirmed(again, &second);
    CHECK_EQ(findingsOf(again).join(u'\n').count(u"alpha"_s), 4); // in main.rs and gen.rs
    CHECK_EQ(made.report.cleared, 2);
    CHECK(!findingsOf(made.report).join(u'\n').contains(u"alpha"_s));
}

TEST(a_call_the_server_finds_is_of_another_function_is_left_out)
{
    Turn turn;
    turn.write(QDir(turn.library).filePath(u"std.rs"_s), u"pub fn add(a: i32, b: i32) -> i32 {\n    a + b\n}\n"_s);
    const FakeRust env({u"--library"_s, turn.library});
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    // As if the call were of the library's add: the project's isn't found.
    turn.write(QDir(turn.root()).filePath(u"src/lib.rs"_s), u"pub fn first() {}\n"_s);
    Manager manager(turn.root(), quick());
    start(manager, u"src/main.rs"_s, 3, u"first"_s);
    const Checked checked = confirmed(byName, &manager);
    CHECK_EQ(findingsOf(checked.report), QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (rust-analyzer)"_s});
    CHECK_EQ(checked.report.cleared, 1);
}

TEST(no_server_is_started_for_the_check_unless_asked)
{
    const FakeRust env;
    Turn turn;
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    Manager manager(turn.root(), quick());
    const Checked untouched = confirmed(byName, &manager);
    CHECK(manager.server(u"rust-analyzer"_s) == nullptr);
    CHECK_EQ(findingsOf(untouched.report), findingsOf(byName));
    // Asked to, it starts one.
    Blast::ServerCheck starting;
    starting.startServers = true;
    const Checked started = confirmed(byName, &manager, starting);
    CHECK(manager.server(u"rust-analyzer"_s) != nullptr);
    CHECK(findingsOf(started.report).join(u'\n').contains(u"(rust-analyzer)"_s));
}

TEST(imports_and_unclear_answers_stay_by_name)
{
    // "Content modified": the server is taking in a change.
    const FakeRust env({u"--content-modified"_s});
    Turn turn;
    Sources before = rustBefore;
    before.append({u"src/util.rs"_s, u"pub fn util() {}\n"_s});
    Sources after = rustAfter;
    after[1].second = QString(u"mod util;\n"_s + after[1].second);
    before[1].second = QString(u"mod util;\n"_s + before[1].second);
    const Blast::Report byName = turn.report(before, after);
    Manager manager(turn.root(), quick());
    start(manager, u"src/main.rs"_s, 4, u"first"_s);
    const Checked checked = confirmed(byName, &manager);
    CHECK_EQ(findingsOf(checked.report), findingsOf(byName));
    CHECK(findingsOf(checked.report).join(u'\n').contains(u"(by name)"_s));
    CHECK_EQ(checked.report.cleared, 0);
}

TEST(imports_are_not_asked_about)
{
    const FakeRust env({}, "PLASMALLM_LSP_CLANGD");
    Turn turn;
    turn.write(QDir(turn.root()).filePath(u"compile_commands.json"_s), u"[]"_s);
    // Bodies on lines of their own: the outline misses a C++ function
    // written on one line (docs/code-map.md's weak spots).
    const QString main = u"#include \"util.h\"\n\nint main()\n{\n    return helper();\n}\n"_s;
    const Sources before{
        {u"src/helper.cpp"_s, u"int helper()\n{\n    return 2;\n}\n\nint other()\n{\n    return 3;\n}\n"_s},
        {u"src/main.cpp"_s, main},
        {u"src/util.h"_s, u"int util();\n"_s},
    };
    const Sources after{
        {u"src/helper.cpp"_s, u"int other()\n{\n    return 3;\n}\n"_s},
        {u"src/main.cpp"_s, main},
    };
    const Blast::Report byName = turn.report(before, after);
    CHECK_EQ(findingsOf(byName), (QStringList{u"src/main.cpp > util.h > 1 - imports src/util.h, which was deleted (by name)"_s,
                                              u"src/main.cpp > helper > 5 - helper() was removed from src/helper.cpp; still called here (by name)"_s}));
    Manager manager(turn.root(), quick());
    start(manager, u"src/helper.cpp"_s, 1, u"other"_s);
    // clangd answers while it reads the project, but finding nothing then
    // confirms nothing: done reading first.
    CHECK(Wait::until([&] {
        const Lsp::Server *server = manager.server(u"clangd"_s);
        return server && server->state() == Lsp::Server::State::Ready;
    }));
    // One question, and it goes to the call, not to the include.
    Blast::ServerCheck one;
    one.maxQuestions = 1;
    CHECK_EQ(findingsOf(confirmed(byName, &manager, one).report),
             (QStringList{u"src/main.cpp > util.h > 1 - imports src/util.h, which was deleted (by name)"_s,
                          u"src/main.cpp > helper > 5 - helper() was removed from src/helper.cpp; still called here (clangd)"_s}));
}

TEST(at_most_so_many_questions_and_so_long)
{
    {
        const FakeRust env;
        Turn turn;
        const Blast::Report byName = turn.report(rustBefore, rustAfter);
        Manager manager(turn.root(), quick());
        start(manager, u"src/main.rs"_s, 3, u"first"_s);
        Blast::ServerCheck one;
        one.maxQuestions = 1;
        const QStringList found = findingsOf(confirmed(byName, &manager, one).report);
        CHECK_EQ(found.size(), 2);
        if (found.size() == 2) {
            CHECK(found.at(0).endsWith(u"(rust-analyzer)"_s));
            CHECK(found.at(1).endsWith(u"(by name)"_s));
        }
    }
    // Answers slower than the limit: by name, once, in time.
    const FakeRust env({u"--slow-answers"_s, u"1200"_s});
    Turn turn;
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    Manager manager(turn.root(), quick());
    start(manager, u"src/main.rs"_s, 3, u"first"_s);
    Blast::ServerCheck brief;
    brief.maxMs = 300;
    auto calls = std::make_shared<int>(0);
    Blast::Report got;
    Blast::confirm(byName, &manager, [calls, &got](const Blast::Report &checked) {
        ++*calls;
        got = checked;
    }, brief);
    CHECK(Wait::until([&] { return *calls > 0; }, 1000));
    CHECK_EQ(findingsOf(got), findingsOf(byName));
    Wait::forMs(1800); // the late answers come, and change nothing
    CHECK_EQ(*calls, 1);
}

TEST(the_check_ends_once_when_the_manager_goes)
{
    const FakeRust env({u"--slow-answers"_s, u"1000"_s});
    Turn turn;
    const Blast::Report byName = turn.report(rustBefore, rustAfter);
    auto manager = std::make_unique<Manager>(turn.root(), quick());
    start(*manager, u"src/main.rs"_s, 3, u"first"_s);
    auto calls = std::make_shared<int>(0);
    Blast::Report got;
    Blast::confirm(byName, manager.get(), [calls, &got](const Blast::Report &checked) {
        ++*calls;
        got = checked;
    });
    manager.reset();
    CHECK(Wait::until([&] { return *calls > 0; }, 3000));
    CHECK_EQ(findingsOf(got), findingsOf(byName));
    Wait::forMs(1500);
    CHECK_EQ(*calls, 1);
}

TEST(nothing_to_check_comes_back_as_it_was)
{
    const FakeRust env;
    Turn turn;
    const Blast::Report nothing = turn.report(rustAfter, rustAfter);
    Manager manager(turn.root(), quick());
    CHECK(confirmed(nothing, &manager).report.text().isEmpty());
    CHECK_EQ(confirmed(turn.report(rustBefore, rustAfter), nullptr).report.findings.size(), 2);
}
