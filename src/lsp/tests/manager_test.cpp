// The Manager against tests/fake_lsp.py, reached through the environment
// overrides the app's own tests use, so nothing installed matters: asking,
// the answers as text, files shown and shown again, "still loading", and
// the promise that each question's Done comes exactly once.

#include "check.h"
#include "manager.h"
#include "servers.h"
#include "wait.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUrl>

#include <cstdio>
#include <memory>

using namespace Qt::StringLiterals;

namespace Lsp::Answers
{
// For CHECK_EQ's message.
static QDebug operator<<(QDebug debug, const Place &place)
{
    return debug << place.path << ':' << place.line << ':' << place.column;
}
}

using Lsp::Manager;
using Status = Lsp::Manager::Status;

namespace
{

// Every server's override set for the test's length: the fake for those
// named, "not installed" for the rest.
struct Overrides {
    static constexpr const char *names[] = {"PLASMALLM_LSP_CLANGD", "PLASMALLM_LSP_RUST_ANALYZER", "PLASMALLM_LSP_QMLLS", "PLASMALLM_LSP_GODOT_PORT",
                                            "PLASMALLM_LSP_GODOT"};
    explicit Overrides(const QList<std::pair<const char *, QString>> &set = {})
    {
        for (const char *name : names) {
            qputenv(name, QByteArray());
        }
        for (const auto &[name, value] : set) {
            qputenv(name, value.toUtf8());
        }
    }
    ~Overrides()
    {
        for (const char *name : names) {
            qunsetenv(name);
        }
    }
};

// The command that starts the fake, as an override says it.
QString fake(const QStringList &extra = {})
{
    QStringList quoted;
    for (const QString &part : QStringList{Wait::python()} + Wait::fakeArguments(extra)) {
        quoted.append(QString(u'"' + part + u'"'));
    }
    return quoted.join(u' ');
}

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
    timing.refusedMs = 200;
    timing.readyWaitMs = 2000;
    timing.answerWaitMs = 1500;
    return timing;
}

void write(const QString &path, const QString &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(text.toUtf8());
}

// A small Rust project: alpha is defined in one file and used in another.
struct Project {
    QTemporaryDir dir;
    Project()
    {
        write(file(u"src/lib.rs"_s), u"pub fn alpha() -> i32 {\n    1\n}\n"_s);
        write(file(u"src/main.rs"_s), u"fn main() {\n    let a = alpha();\n    alpha();\n}\n"_s);
    }
    QString path() const
    {
        return dir.path();
    }
    QString file(const QString &rel) const
    {
        return dir.filePath(rel);
    }
    QString uri(const QString &rel) const
    {
        return QUrl::fromLocalFile(file(rel)).toString();
    }
};

struct Answer {
    int calls = 0;
    Status status = Status::Error;
    QString text;
};

Manager::Done into(Answer &answer)
{
    return [&answer](Status status, const QString &text) {
        ++answer.calls;
        answer.status = status;
        answer.text = text;
    };
}

Answer definitionOf(Manager &manager, const QString &path, int line, const QString &name, int column = 0)
{
    Answer answer;
    manager.definition(path, line, name, column, into(answer));
    CHECK(Wait::until([&] { return answer.calls > 0; }));
    return answer;
}

Answer referencesOf(Manager &manager, const QString &path, int line, const QString &name)
{
    Answer answer;
    manager.references(path, line, name, 0, into(answer));
    CHECK(Wait::until([&] { return answer.calls > 0; }));
    return answer;
}

Answer implementationsOf(Manager &manager, const QString &path, int line, const QString &name)
{
    Answer answer;
    manager.implementations(path, line, name, 0, into(answer));
    CHECK(Wait::until([&] { return answer.calls > 0; }));
    return answer;
}

// A trait implemented in two files, for implementations().
void writeShapes(const Project &project)
{
    write(project.file(u"src/shape.rs"_s), u"pub trait Shape {\n    fn area(&self) -> f64;\n}\n"_s);
    write(project.file(u"src/circle.rs"_s), u"pub struct Circle;\n\nimpl Shape for Circle {\n    fn area(&self) -> f64 { 3.0 }\n}\n"_s);
    write(project.file(u"src/square.rs"_s), u"pub struct Square;\n\nimpl Shape for Square {\n    fn area(&self) -> f64 { 1.0 }\n}\n"_s);
}

// Asks the fake itself, through the server the manager runs.
QJsonValue askFake(Manager &manager, const QString &method, const QString &id = u"rust-analyzer"_s)
{
    Lsp::Server *server = manager.server(id);
    CHECK(server);
    bool done = false;
    QJsonValue answer;
    if (server) {
        server->request(
            method,
            QJsonObject(),
            [&](const QJsonValue &result) {
                done = true;
                answer = result;
            },
            [&](int, const QString &) {
                done = true;
            });
        CHECK(Wait::until([&] { return done; }));
    }
    return answer;
}

bool fakeWasAsked(Manager &manager, const QString &method)
{
    return askFake(manager, u"fake/received"_s).toArray().contains(QJsonValue(method));
}

// Each serverEnded, in order.
struct Ends {
    QStringList ids;
    QStringList whys;
    QStringList tails;
    explicit Ends(Manager &manager)
    {
        QObject::connect(&manager, &Manager::serverEnded, &manager, [this](const QString &id, const QString &why, const QString &tail) {
            ids.append(id);
            whys.append(why);
            tails.append(tail);
        });
    }
};

const QString alphaDefined = u"src/lib.rs:1:8: pub fn alpha() -> i32 {"_s;

}

TEST(available_and_serverFor_follow_the_overrides)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    CHECK_EQ(manager.available(), QStringList{u"rust-analyzer"_s});
    CHECK_EQ(manager.serverFor(u"src/main.rs"_s), u"rust-analyzer"_s);
    CHECK(manager.serverFor(u"a.cpp"_s).isEmpty());
    CHECK(manager.serverFor(u"notes.txt"_s).isEmpty());
    CHECK_EQ(manager.languages(), u"Rust (rust-analyzer)"_s);
}

TEST(a_definition_comes_back_as_path_line_column_and_code)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    const Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::Ok);
    CHECK_EQ(answer.text, alphaDefined);
    // A column in place of the name.
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 3, QString(), 6).text, alphaDefined);
    // An absolute path inside the project is fine too.
    CHECK_EQ(definitionOf(manager, project.file(u"src/main.rs"_s), 3, u"alpha"_s).text, alphaDefined);
}

TEST(references_come_back_sorted_and_counted)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    const Answer answer = referencesOf(manager, u"src/main.rs"_s, 3, u"alpha"_s);
    CHECK(answer.status == Status::Ok);
    CHECK_EQ(answer.text,
             u"3 references in 2 files, the definition included:\n"
             u"src/lib.rs:1:8: pub fn alpha() -> i32 {\n"
             u"src/main.rs:2:13: let a = alpha();\n"
             u"src/main.rs:3:5: alpha();"_s);
}

TEST(implementations_come_back_sorted_and_counted)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    writeShapes(project);
    Manager manager(project.path(), quick());
    Answer answer = implementationsOf(manager, u"src/shape.rs"_s, 1, u"Shape"_s);
    CHECK(answer.status == Status::Ok);
    CHECK_EQ(answer.text,
             u"2 implementations in 2 files:\n"
             u"src/circle.rs:3:16: impl Shape for Circle {\n"
             u"src/square.rs:3:16: impl Shape for Square {"_s);
    CHECK(fakeWasAsked(manager, u"textDocument/implementation"_s));
    answer = implementationsOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::Ok);
    CHECK(answer.text.startsWith(u"rust-analyzer found nothing implementing it there"_s));
}

TEST(a_server_that_doesnt_answer_implementations_is_NoServer)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--no-implementations"_s})}, {"PLASMALLM_LSP_QMLLS", fake()}});
    Project project;
    writeShapes(project);
    write(project.file(u"Main.qml"_s), u"import QtQuick\n\nItem {\n}\n"_s);
    Manager manager(project.path(), quick());
    // qmlls doesn't say it can: not even started for it.
    Answer answer = implementationsOf(manager, u"Main.qml"_s, 3, u"Item"_s);
    CHECK(answer.status == Status::NoServer);
    CHECK_EQ(answer.text, u"qmlls doesn't answer where things are implemented"_s);
    CHECK(manager.server(u"qmlls"_s) == nullptr);
    // One the table says can, whose answer to `initialize` doesn't say so.
    answer = implementationsOf(manager, u"src/shape.rs"_s, 1, u"Shape"_s);
    CHECK(answer.status == Status::NoServer);
    CHECK_EQ(answer.text, u"rust-analyzer doesn't answer where things are implemented"_s);
    CHECK(!fakeWasAsked(manager, u"textDocument/implementation"_s));
    // Its other questions still go to it.
    CHECK(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).status == Status::Ok);
}

TEST(a_definition_comes_back_as_places_too)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    struct Got {
        int calls = 0;
        Status status = Status::Error;
        QList<Lsp::Answers::Place> places;
    };
    const auto ask = [&](const QString &path, int line, const QString &name) {
        Got got;
        manager.definitionPlaces(path, line, name, 0, [&got](Status status, const QList<Lsp::Answers::Place> &places, const QString &) {
            ++got.calls;
            got.status = status;
            got.places = places;
        });
        CHECK_EQ(got.calls, 0); // never before the call returns
        CHECK(Wait::until([&] { return got.calls > 0; }));
        return got;
    };
    const Got found = ask(u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(found.status == Status::Ok);
    const QString lib = QFileInfo(project.file(u"src/lib.rs"_s)).canonicalFilePath();
    CHECK_EQ(found.places, (QList<Lsp::Answers::Place>{{lib, 1, 8}}));
    // Nothing defines `main`'s `let` the fake knows of: none, and Ok.
    write(project.file(u"src/main.rs"_s), u"fn main() {\n    let a = gone();\n}\n"_s);
    const Got none = ask(u"src/main.rs"_s, 2, u"gone"_s);
    CHECK(none.status == Status::Ok);
    CHECK(none.places.isEmpty());
    // One that can't be asked: no places.
    const Got refused = ask(u"src/main.rs"_s, 2, u"absent"_s);
    CHECK(refused.status == Status::Error);
    CHECK(refused.places.isEmpty());
    CHECK_EQ(ask(u"src/main.rs"_s, 2, u"gone"_s).calls, 1);
}

TEST(a_change_told_goes_to_the_server_before_the_next_question)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    // lib.rs isn't open: told as a watched file, which would wait for the
    // changes timer, but the question takes it along.
    write(project.file(u"src/lib.rs"_s), u"pub fn beta() {}\n"_s);
    manager.fileChanged(u"src/lib.rs"_s);
    definitionOf(manager, u"src/main.rs"_s, 3, u"alpha"_s);
    QStringList received;
    for (const QJsonValue &method : askFake(manager, u"fake/received"_s).toArray()) {
        received.append(method.toString());
    }
    const qsizetype watched = received.indexOf(u"workspace/didChangeWatchedFiles"_s);
    const qsizetype lastQuestion = received.lastIndexOf(u"textDocument/definition"_s);
    CHECK(watched >= 0);
    CHECK(watched < lastQuestion);
}

TEST(links_are_read_as_places_too)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--links"_s})}});
    Project project;
    Manager manager(project.path(), quick());
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
}

TEST(a_question_that_cant_be_asked_says_why)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"gamma"_s);
    CHECK(answer.status == Status::Error);
    CHECK_EQ(answer.text, u"`gamma` isn't on line 2 of src/main.rs, which reads: let a = alpha();"_s);
    answer = definitionOf(manager, u"src/main.rs"_s, 5, u"alpha"_s);
    CHECK_EQ(answer.text, u"Line 5 is past the end of src/main.rs, which has 4 lines"_s);
    answer = definitionOf(manager, u"src/main.rs"_s, 2, QString());
    CHECK(answer.text.startsWith(u"Give the name"_s));
    answer = definitionOf(manager, u"src/main.rs"_s, 2, QString(), 40);
    CHECK(answer.text.startsWith(u"Column 40 is past the end of line 2"_s));
    // None of these needed the server.
    CHECK(manager.server(u"rust-analyzer"_s) == nullptr);
}

TEST(a_path_outside_the_project_is_refused)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    QTemporaryDir elsewhere;
    write(elsewhere.filePath(u"x.rs"_s), u"fn x() {}\n"_s);
    Manager manager(project.path(), quick());
    for (const QString &path : {u"../x.rs"_s, elsewhere.filePath(u"x.rs"_s)}) {
        const Answer answer = definitionOf(manager, path, 1, u"x"_s);
        CHECK(answer.status == Status::Error);
        CHECK(answer.text.contains(u"is outside the project"_s));
    }
    // Nor through a link inside it.
    CHECK(QFile::link(elsewhere.filePath(u"x.rs"_s), project.file(u"link.rs"_s)));
    CHECK(definitionOf(manager, u"link.rs"_s, 1, u"x"_s).text.contains(u"is outside the project"_s));
    CHECK_EQ(definitionOf(manager, u"src/nope.rs"_s, 1, u"x"_s).text, u"There's no file src/nope.rs in the project"_s);
}

TEST(a_file_no_server_serves_is_NoServer_with_why)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    write(project.file(u"notes.txt"_s), u"alpha\n"_s);
    write(project.file(u"Makefile"_s), u"alpha:\n"_s);
    write(project.file(u"a.cpp"_s), u"int alpha();\n"_s);
    Manager manager(project.path(), quick());
    Answer answer = definitionOf(manager, u"notes.txt"_s, 1, u"alpha"_s);
    CHECK(answer.status == Status::NoServer);
    CHECK_EQ(answer.text, u"No language server serves .txt files"_s);
    CHECK_EQ(definitionOf(manager, u"Makefile"_s, 1, u"alpha"_s).text, u"No language server serves files without an extension, like Makefile"_s);
    answer = definitionOf(manager, u"a.cpp"_s, 1, u"alpha"_s);
    CHECK(answer.status == Status::NoServer);
    CHECK_EQ(answer.text, u"clangd isn't installed"_s);
}

TEST(clangd_needs_compile_commands_and_answers_while_indexing)
{
    const Overrides env({{"PLASMALLM_LSP_CLANGD", fake({u"--progress"_s, u"3000"_s})}});
    QTemporaryDir root;
    write(QDir(root.path()).filePath(u"src/a.cpp"_s), u"int beta() { return 1; }\nint main() { return beta(); }\n"_s);
    Manager manager(root.path(), quick());
    Answer answer = definitionOf(manager, u"src/a.cpp"_s, 2, u"beta"_s);
    CHECK(answer.status == Status::NoServer);
    CHECK(answer.text.contains(u"compile_commands.json"_s));
    CHECK(answer.text.contains(u"CMAKE_EXPORT_COMPILE_COMMANDS"_s));
    // The build's own folder is looked in, as clangd does.
    write(QDir(root.path()).filePath(u"build/compile_commands.json"_s), u"[]"_s);
    answer = definitionOf(manager, u"src/a.cpp"_s, 2, u"beta"_s);
    CHECK(answer.status == Status::Ok);
    // Asked at once, though its index is still being made; the answer says
    // so.
    CHECK_EQ(answer.text,
             u"src/a.cpp:1:5: int beta() { return 1; }\n"
             u"(clangd is still reading the project (indexing: 12/80 (45 %)): what's in files it hasn't read yet may be missing.)"_s);
}

TEST(done_never_comes_before_the_call_returns)
{
    const Overrides env;
    Project project;
    Manager manager(project.path(), quick());
    Answer answer;
    manager.definition(u"../outside.rs"_s, 1, u"x"_s, 0, into(answer));
    CHECK_EQ(answer.calls, 0);
    CHECK(Wait::until([&] { return answer.calls > 0; }));
    Wait::forMs(50);
    CHECK_EQ(answer.calls, 1);
}

TEST(a_server_still_loading_answers_StillLoading_in_time)
{
    // Busy for 2 s, as rust-analyzer says it is; the manager waits 0.4 s.
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--status"_s, u"2000"_s})}});
    Project project;
    Lsp::Timing timing = quick();
    timing.readyWaitMs = 400;
    Manager manager(project.path(), timing);
    QElapsedTimer took;
    took.start();
    Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(took.elapsed() < 1500);
    CHECK(answer.status == Status::StillLoading);
    CHECK_EQ(answer.text, u"rust-analyzer is still reading the project (loading the workspace); ask again in a minute"_s);
    // It keeps loading meanwhile; asked again once it's done, it answers.
    CHECK(Wait::until([&] { return manager.server(u"rust-analyzer"_s)->state() == Lsp::Server::State::Ready; }, 4000));
    answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::Ok);
    CHECK_EQ(answer.text, alphaDefined);
}

TEST(a_server_still_starting_says_so)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--slow-init"_s, u"1500"_s})}});
    Project project;
    Lsp::Timing timing = quick();
    timing.startTimeoutMs = 3000;
    timing.readyWaitMs = 300;
    Manager manager(project.path(), timing);
    const Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::StillLoading);
    CHECK_EQ(answer.text, u"rust-analyzer is still starting; ask again in a minute"_s);
}

TEST(content_modified_is_still_loading)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--content-modified"_s})}});
    Project project;
    Manager manager(project.path(), quick());
    const Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::StillLoading);
    CHECK(answer.text.contains(u"ask again"_s));
}

TEST(a_server_that_doesnt_answer_in_time_is_an_error)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--slow-answers"_s, u"3000"_s})}});
    Project project;
    Lsp::Timing timing = quick();
    timing.answerWaitMs = 300;
    Manager manager(project.path(), timing);
    const Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::Error);
    CHECK_EQ(answer.text, u"rust-analyzer didn't answer within 0.3 s"_s);
}

TEST(a_file_is_shown_once_and_again_when_it_changes)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    definitionOf(manager, u"src/main.rs"_s, 3, u"alpha"_s);
    int opened = 0;
    for (const QJsonValue &method : askFake(manager, u"fake/received"_s).toArray()) {
        opened += method.toString() == u"textDocument/didOpen" ? 1 : 0;
    }
    CHECK_EQ(opened, 1);
    CHECK_EQ(askFake(manager, u"fake/open"_s).toObject().value(project.uri(u"src/main.rs"_s)).toInt(), 1);
    // Changed on disk, by a command the app didn't hear of: shown again
    // before the next question, which is about the new text.
    write(project.file(u"src/main.rs"_s), u"// moved down\nfn main() {\n    let a = alpha();\n    alpha();\n}\n"_s);
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 4, u"alpha"_s).text, alphaDefined);
    CHECK_EQ(askFake(manager, u"fake/open"_s).toObject().value(project.uri(u"src/main.rs"_s)).toInt(), 2);
}

TEST(at_most_50_files_are_kept_open)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    for (int n = 0; n < 52; ++n) {
        write(project.file(u"src/f%1.rs"_s.arg(n)), u"fn main() { alpha(); }\n"_s);
    }
    Manager manager(project.path(), quick());
    for (int n = 0; n < 52; ++n) {
        CHECK_EQ(definitionOf(manager, u"src/f%1.rs"_s.arg(n), 1, u"alpha"_s).text, alphaDefined);
    }
    const QJsonObject open = askFake(manager, u"fake/open"_s).toObject();
    CHECK_EQ(open.size(), 50);
    CHECK(!open.contains(project.uri(u"src/f0.rs"_s)));
    CHECK(!open.contains(project.uri(u"src/f1.rs"_s)));
    CHECK(open.contains(project.uri(u"src/f51.rs"_s)));
    // The first, asked about again, is opened again.
    CHECK_EQ(definitionOf(manager, u"src/f0.rs"_s, 1, u"alpha"_s).text, alphaDefined);
}

TEST(a_changed_file_is_told_to_the_running_server)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    // Before any server runs, there's no one to tell.
    manager.fileChanged(u"src/lib.rs"_s);
    CHECK(manager.server(u"rust-analyzer"_s) == nullptr);
    definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    // One not open: told as a watched file.
    write(project.file(u"src/lib.rs"_s), u"pub fn alpha() -> i32 {\n    2\n}\n"_s);
    manager.fileChanged(u"src/lib.rs"_s);
    // One open: its new text, at once.
    write(project.file(u"src/main.rs"_s), u"fn main() {\n    alpha();\n}\n"_s);
    manager.fileChanged(project.file(u"src/main.rs"_s));
    // Outside the project: nothing.
    manager.fileChanged(u"/etc/hostname"_s);
    QJsonArray watched;
    CHECK(Wait::until([&] {
        watched = askFake(manager, u"fake/watched"_s).toArray();
        return watched.size() >= 2;
    }));
    CHECK_EQ(watched,
             (QJsonArray{QJsonObject{{u"uri"_s, project.uri(u"src/lib.rs"_s)}, {u"type"_s, 2}},
                         QJsonObject{{u"uri"_s, project.uri(u"src/main.rs"_s)}, {u"type"_s, 2}}}));
    CHECK_EQ(askFake(manager, u"fake/open"_s).toObject().value(project.uri(u"src/main.rs"_s)).toInt(), 2);
}

TEST(the_sweep_tells_of_files_written_since)
{
    if (QStandardPaths::findExecutable(u"git"_s).isEmpty()) {
        std::printf("     (skipped: no git)\n");
        return;
    }
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    write(project.file(u".gitignore"_s), u"ignored.rs\n"_s);
    CHECK_EQ(QProcess::execute(u"git"_s, {u"-C"_s, project.path(), u"init"_s, u"-q"_s}), 0);
    Manager manager(project.path(), quick());
    definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    Wait::forMs(30);
    const QDateTime since = QDateTime::currentDateTime();
    Wait::forMs(30);
    write(project.file(u"src/lib.rs"_s), u"pub fn alpha() -> i32 {\n    3\n}\n"_s);
    write(project.file(u"ignored.rs"_s), u"fn x() {}\n"_s);
    manager.sweep(since);
    QJsonArray watched;
    CHECK(Wait::until([&] {
        watched = askFake(manager, u"fake/watched"_s).toArray();
        return !watched.isEmpty();
    }));
    // Not main.rs, written before; not what git ignores.
    CHECK_EQ(watched, (QJsonArray{QJsonObject{{u"uri"_s, project.uri(u"src/lib.rs"_s)}, {u"type"_s, 2}}}));
}

TEST(a_crash_mid_question_is_told_and_the_next_question_starts_it_again)
{
    QTemporaryDir counts;
    const QString count = counts.filePath(u"count"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--slow-answers"_s, u"800"_s, u"--count-file"_s, count})}});
    Project project;
    Manager manager(project.path(), quick());
    Answer answer;
    manager.definition(u"src/main.rs"_s, 2, u"alpha"_s, 0, into(answer));
    CHECK(Wait::until([&] { return manager.server(u"rust-analyzer"_s) && fakeWasAsked(manager, u"textDocument/definition"_s); }));
    manager.server(u"rust-analyzer"_s)->request(u"fake/abort"_s, QJsonObject(), nullptr, nullptr);
    CHECK(Wait::until([&] { return answer.calls > 0; }));
    CHECK(answer.status == Status::Error);
    CHECK_EQ(answer.text, u"rust-analyzer crashed"_s);
    // Started again, and shown the file again: the fake knows only what
    // it's shown.
    answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::Ok);
    CHECK_EQ(answer.text, alphaDefined);
    QFile file(count);
    CHECK(file.open(QIODevice::ReadOnly));
    CHECK_EQ(file.readAll().count('\n'), 2);
}

TEST(a_crash_while_starting_is_tried_once_more_then_told)
{
    QTemporaryDir counts;
    const QString count = counts.filePath(u"count"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--crash-on-init"_s, u"--count-file"_s, count})}});
    Project project;
    Manager manager(project.path(), quick());
    const Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK(answer.status == Status::Error);
    CHECK(answer.text.startsWith(u"rust-analyzer crashed\n"_s));
    CHECK(answer.text.contains(u"boom: crashed on initialize"_s));
    QFile file(count);
    CHECK(file.open(QIODevice::ReadOnly));
    CHECK_EQ(file.readAll().count('\n'), 2);
}

TEST(a_server_ending_is_told_with_its_stderr_for_the_log)
{
    {
        const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--crash-on-init"_s})}});
        Project project;
        Manager manager(project.path(), quick());
        Ends ends(manager);
        definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
        // Started twice, so it crashed twice.
        CHECK(Wait::until([&] { return ends.ids.size() == 2; }));
        CHECK_EQ(ends.ids, (QStringList{u"rust-analyzer"_s, u"rust-analyzer"_s}));
        CHECK_EQ(ends.whys, (QStringList{u"rust-analyzer crashed"_s, u"rust-analyzer crashed"_s}));
        CHECK_EQ(ends.tails, (QStringList{u"boom: crashed on initialize"_s, u"boom: crashed on initialize"_s}));
    }
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    Manager manager(project.path(), quick());
    Ends ends(manager);
    CHECK(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).status == Status::Ok);
    manager.stopAll();
    CHECK(Wait::until([&] { return !ends.ids.isEmpty(); }));
    CHECK_EQ(ends.ids, QStringList{u"rust-analyzer"_s});
    CHECK_EQ(ends.whys, QStringList{u"rust-analyzer was stopped"_s});
    CHECK_EQ(ends.tails, QStringList{QString()});
}

TEST(each_done_comes_once_when_the_manager_goes)
{
    // Waiting for the server to start, and asked and waiting for the
    // answer: both told, once.
    QTemporaryDir files;
    const QString pidFile = files.filePath(u"pid"_s);
    for (const QStringList &slow : {QStringList{u"--slow-init"_s, u"3000"_s}, QStringList{u"--slow-answers"_s, u"3000"_s}}) {
        const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake(slow + QStringList{u"--pid-file"_s, pidFile})}});
        Project project;
        Lsp::Timing timing = quick();
        timing.startTimeoutMs = 5000;
        auto manager = std::make_unique<Manager>(project.path(), timing);
        Answer first;
        Answer second;
        manager->definition(u"src/main.rs"_s, 2, u"alpha"_s, 0, into(first));
        manager->references(u"src/main.rs"_s, 3, u"alpha"_s, 0, into(second));
        if (slow.first() == u"--slow-answers") {
            CHECK(Wait::until([&] { return fakeWasAsked(*manager, u"textDocument/references"_s); }));
        } else {
            CHECK(Wait::until([&] { return QFile::exists(pidFile); }));
        }
        CHECK_EQ(first.calls + second.calls, 0);
        QFile file(pidFile);
        CHECK(file.open(QIODevice::ReadOnly));
        const qint64 pid = file.readAll().trimmed().toLongLong();
        manager.reset();
        CHECK(Wait::until([&] { return first.calls > 0 && second.calls > 0; }));
        Wait::forMs(300);
        CHECK_EQ(first.calls, 1);
        CHECK_EQ(second.calls, 1);
        CHECK(first.status == Status::Error);
        CHECK(first.text.contains(u"were stopped"_s));
        CHECK(Wait::until([&] { return Wait::gone(pid); }));
        QFile::remove(pidFile);
    }
}

TEST(stopAll_tells_what_waits_and_a_later_question_starts_it_again)
{
    // rust-analyzer asked and slow to answer; clangd still starting.
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--slow-answers"_s, u"600"_s})},
                         {"PLASMALLM_LSP_CLANGD", fake({u"--slow-init"_s, u"3000"_s})}});
    Project project;
    write(project.file(u"a.cpp"_s), u"int beta() { return 1; }\n"_s);
    write(project.file(u"compile_flags.txt"_s), u"-std=c++17\n"_s);
    Lsp::Timing timing = quick();
    timing.startTimeoutMs = 5000;
    Manager manager(project.path(), timing);
    Answer answer;
    Answer starting;
    manager.definition(u"src/main.rs"_s, 2, u"alpha"_s, 0, into(answer));
    manager.definition(u"a.cpp"_s, 1, u"beta"_s, 0, into(starting));
    CHECK(Wait::until([&] { return manager.server(u"rust-analyzer"_s) && fakeWasAsked(manager, u"textDocument/definition"_s); }));
    const qint64 pid = manager.server(u"rust-analyzer"_s)->processId();
    const qint64 clangd = manager.server(u"clangd"_s)->processId();
    CHECK(manager.server(u"clangd"_s)->state() == Lsp::Server::State::Starting);
    manager.stopAll();
    CHECK(Wait::until([&] { return answer.calls > 0 && starting.calls > 0; }));
    CHECK(answer.status == Status::Error);
    CHECK_EQ(answer.text, u"rust-analyzer was stopped"_s);
    CHECK_EQ(starting.text, u"clangd was stopped"_s);
    CHECK(Wait::until([&] { return Wait::gone(pid) && Wait::gone(clangd); }));
    Wait::forMs(800);
    CHECK_EQ(answer.calls, 1);
    CHECK_EQ(starting.calls, 1);
    answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK_EQ(answer.text, alphaDefined);
}

TEST(shared_gives_one_manager_per_folder_until_let_go)
{
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Project project;
    QTemporaryDir other;
    std::shared_ptr<Manager> a = Manager::shared(project.path());
    std::shared_ptr<Manager> b = Manager::shared(project.path() + u"/src/.."_s);
    CHECK(a == b);
    CHECK(a != Manager::shared(other.path()));
    CHECK_EQ(a->root(), QFileInfo(project.path()).canonicalFilePath());
    // With the real times: ready a moment and a half after it starts.
    const Answer answer = definitionOf(*a, u"src/main.rs"_s, 2, u"alpha"_s);
    CHECK_EQ(answer.text, alphaDefined);
    const qint64 pid = a->server(u"rust-analyzer"_s)->processId();
    a.reset();
    Wait::forMs(200);
    CHECK(!Wait::gone(pid));
    b.reset();
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(the_real_servers_are_found_where_installed)
{
    // No overrides: what this computer has. Only `rust-analyzer --version`
    // runs, once; no server starts.
    for (const char *name : Overrides::names) {
        qunsetenv(name);
    }
    QTemporaryDir root;
    Manager manager(root.path());
    QElapsedTimer took;
    took.start();
    const QStringList available = manager.available();
    std::printf("     (here: %s, in %lld ms)\n", qPrintable(manager.languages()), static_cast<long long>(took.elapsed()));
    CHECK(took.elapsed() < 4000);
    CHECK_EQ(available.contains(u"clangd"_s), !QStandardPaths::findExecutable(u"clangd"_s).isEmpty());
    // Godot only for a Godot project.
    CHECK(!available.contains(u"godot"_s));
    write(QDir(root.path()).filePath(u"project.godot"_s), u"[application]\n"_s);
    CHECK(manager.available().contains(u"godot"_s));
}

TEST(godot_away_or_on_another_project_starts_one_of_ours)
{
    // With Godot installed, a project its editor doesn't serve gets a Godot
    // of ours, started without its editor.
    QTemporaryDir project;
    const QDir dir(project.path());
    write(dir.filePath(u"project.godot"_s), u"config_version=5\n"_s);
    write(dir.filePath(u"main.gd"_s), u"func alpha():\n\tpass\n\nfunc _ready():\n\talpha()\n"_s);
    QTemporaryDir other;
    Wait::FakeGodot editor(other.path());
    QTcpServer probe;
    CHECK(probe.listen(QHostAddress::LocalHost));
    const quint16 nobody = probe.serverPort();
    probe.close();
    for (const quint16 port : {editor.port, nobody}) {
        const Overrides env({{"PLASMALLM_LSP_GODOT_PORT", QString::number(port)}, {"PLASMALLM_LSP_GODOT", fake({u"--port"_s, u"{port}"_s})}});
        Manager manager(project.path(), quick());
        const Answer answer = definitionOf(manager, u"main.gd"_s, 5, u"alpha"_s);
        CHECK(answer.status == Status::Ok);
        CHECK(answer.text.startsWith(u"main.gd:1:"_s));
        CHECK(manager.server(u"godot"_s)->processId() > 0);
    }
    // Slow to listen: still starting, and said so.
    const Overrides env({{"PLASMALLM_LSP_GODOT_PORT", QString::number(nobody)},
                         {"PLASMALLM_LSP_GODOT", fake({u"--port"_s, u"{port}"_s, u"--listen-after"_s, u"3000"_s})}});
    Lsp::Timing timing = quick();
    timing.readyWaitMs = 500;
    Manager manager(project.path(), timing);
    const Answer waiting = definitionOf(manager, u"main.gd"_s, 5, u"alpha"_s);
    CHECK(waiting.status == Status::StillLoading);
    CHECK_EQ(waiting.text,
             u"Godot is still opening this project without its editor (the first time, it imports the project's files first); ask again in a "
             u"minute"_s);
}

TEST(godot_away_or_on_another_project_is_no_server)
{
    // Godot's editor isn't always open, nor always on this project: that's
    // no server for now, so the app answers with code_map instead.
    QTemporaryDir project;
    const QDir dir(project.path());
    write(dir.filePath(u"project.godot"_s), u"config_version=5\n"_s);
    write(dir.filePath(u"main.gd"_s), u"func alpha():\n\tpass\n\nfunc _ready():\n\talpha()\n"_s);
    {
        QTemporaryDir other;
        Wait::FakeGodot godot(other.path());
        const Overrides env({{"PLASMALLM_LSP_GODOT_PORT", QString::number(godot.port)}});
        Manager manager(project.path(), quick());
        const Answer answer = definitionOf(manager, u"main.gd"_s, 5, u"alpha"_s);
        CHECK(answer.status == Status::NoServer);
        CHECK_EQ(answer.text,
                 u"Godot has another project open (%1), not this one: open this project in the Godot editor, or close the other one"_s.arg(
                     QDir::toNativeSeparators(other.path())));
    }
    {
        // A port nobody listens on: the editor isn't open.
        QTcpServer probe;
        CHECK(probe.listen(QHostAddress::LocalHost));
        const quint16 port = probe.serverPort();
        probe.close();
        const Overrides env({{"PLASMALLM_LSP_GODOT_PORT", QString::number(port)}});
        Manager manager(project.path(), quick());
        const Answer answer = definitionOf(manager, u"main.gd"_s, 5, u"alpha"_s);
        CHECK(answer.status == Status::NoServer);
        CHECK(answer.text.startsWith(u"Godot's editor isn't open, or its language server is off (127.0.0.1:%1: "_s.arg(port)));
    }
    {
        // This project open: an answer.
        Wait::FakeGodot godot(project.path());
        const Overrides env({{"PLASMALLM_LSP_GODOT_PORT", QString::number(godot.port)}});
        Manager manager(project.path(), quick());
        const Answer answer = definitionOf(manager, u"main.gd"_s, 5, u"alpha"_s);
        CHECK(answer.status == Status::Ok);
        CHECK(answer.text.startsWith(u"main.gd:1:"_s));
        // Its references come with a word about comments.
        const Answer references = referencesOf(manager, u"main.gd"_s, 1, u"alpha"_s);
        CHECK(references.status == Status::Ok);
        CHECK(references.text.contains(u"main.gd:5:"_s));
        CHECK(references.text.endsWith(u"(Godot may also list the name where a comment mentions it.)"_s));
    }
}

namespace
{
QString textOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}
}

TEST(restarting_the_servers_sets_them_up_again)
{
    // A server keeps the command it was made with, until restartServers():
    // then the next question starts the one findServer() gives now (how
    // the user's thread share reaches a running clangd).
    Project project;
    QTemporaryDir logs;
    const QString first = logs.filePath(u"first"_s);
    const QString second = logs.filePath(u"second"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--log-file"_s, first})}});
    Manager manager(project.path(), quick());
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    qputenv("PLASMALLM_LSP_RUST_ANALYZER", fake({u"--log-file"_s, second}).toUtf8());
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 3, u"alpha"_s).text, alphaDefined);
    CHECK(textOf(second).isEmpty());
    manager.restartServers();
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    CHECK(textOf(second).contains(u"textDocument/definition"_s));
    CHECK_EQ(textOf(first).count(u"textDocument/definition"_s), 2);
}

TEST(restarting_every_folders_servers)
{
    // The app's setting is for every folder: each shared manager's server
    // is a new one after restartAllServers().
    Project project;
    QTemporaryDir logs;
    const QString pidFile = logs.filePath(u"pid"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--pid-file"_s, pidFile})}});
    const std::shared_ptr<Manager> manager = Manager::shared(project.path());
    CHECK_EQ(definitionOf(*manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    const qint64 before = textOf(pidFile).trimmed().toLongLong();
    Manager::restartAllServers();
    CHECK(Wait::until([&] { return Wait::gone(before); }));
    CHECK_EQ(definitionOf(*manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    const qint64 after = textOf(pidFile).trimmed().toLongLong();
    CHECK(after != 0 && after != before);
}

namespace
{
// A kind switched off for as long as this lives.
struct SwitchedOff {
    QString id;
    explicit SwitchedOff(const QString &kind)
        : id(kind)
    {
        Lsp::setServerOn(id, false);
    }
    ~SwitchedOff()
    {
        Lsp::setServerOn(id, true);
    }
};

bool stopped(Manager &manager, const QString &id)
{
    const Lsp::Server *server = manager.server(id);
    return server && server->state() == Lsp::Server::State::Stopped;
}

bool answering(Manager &manager, const QString &id)
{
    const Lsp::Server *server = manager.server(id);
    return server && (server->state() == Lsp::Server::State::Ready || server->state() == Lsp::Server::State::Loading);
}

// Runs git in `folder`, away from the user's own settings.
bool git(const QString &folder, const QStringList &arguments)
{
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(u"GIT_CONFIG_GLOBAL"_s, u"/dev/null"_s);
    env.insert(u"GIT_CONFIG_NOSYSTEM"_s, u"1"_s);
    for (const char *name : {"GIT_AUTHOR_NAME", "GIT_COMMITTER_NAME"}) {
        env.insert(QString::fromLatin1(name), u"Test"_s);
    }
    for (const char *name : {"GIT_AUTHOR_EMAIL", "GIT_COMMITTER_EMAIL"}) {
        env.insert(QString::fromLatin1(name), u"test@example.com"_s);
    }
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(folder);
    process.start(u"git"_s, arguments);
    return process.waitForFinished(20000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}
}

TEST(a_server_switched_off_is_no_server_and_stops_where_it_runs)
{
    Project project;
    write(project.file(u"ui/Main.qml"_s), u"int beta = 1\nbeta\n"_s);
    QTemporaryDir logs;
    const QString pidFile = logs.filePath(u"pid"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--pid-file"_s, pidFile})}, {"PLASMALLM_LSP_QMLLS", fake()}});
    Manager manager(project.path(), quick());
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    CHECK(definitionOf(manager, u"ui/Main.qml"_s, 2, u"beta"_s).status == Status::Ok);
    Lsp::Server *qmlls = manager.server(u"qmlls"_s);
    const qint64 pid = textOf(pidFile).trimmed().toLongLong();
    {
        const SwitchedOff off(u"rust-analyzer"_s);
        Manager::restartAllServers(u"rust-analyzer"_s);
        CHECK(manager.server(u"rust-analyzer"_s) == nullptr);
        // Only that kind: qmlls runs on, the same one.
        CHECK(manager.server(u"qmlls"_s) == qmlls);
        CHECK(answering(manager, u"qmlls"_s));
        CHECK(Wait::until([&] { return Wait::gone(pid); }));
        const Answer answer = definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s);
        CHECK(answer.status == Status::NoServer);
        CHECK_EQ(answer.text, u"rust-analyzer is switched off in Settings (Tools)"_s);
        CHECK(!manager.available().contains(u"rust-analyzer"_s));
        CHECK(manager.serverFor(u"src/main.rs"_s).isEmpty());
        // Nothing was started for the question.
        CHECK(manager.server(u"rust-analyzer"_s) == nullptr);
    }
    CHECK(manager.available().contains(u"rust-analyzer"_s));
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
}

TEST(restarting_one_kind_leaves_the_others)
{
    Project project;
    write(project.file(u"ui/Main.qml"_s), u"int beta = 1\nbeta\n"_s);
    QTemporaryDir logs;
    const QString rustPid = logs.filePath(u"rust"_s);
    const QString qmlPid = logs.filePath(u"qml"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--pid-file"_s, rustPid})}, {"PLASMALLM_LSP_QMLLS", fake({u"--pid-file"_s, qmlPid})}});
    Manager manager(project.path(), quick());
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    CHECK(definitionOf(manager, u"ui/Main.qml"_s, 2, u"beta"_s).status == Status::Ok);
    const qint64 rust = textOf(rustPid).trimmed().toLongLong();
    const qint64 qml = textOf(qmlPid).trimmed().toLongLong();
    Lsp::Server *qmlls = manager.server(u"qmlls"_s);
    manager.restartServers(u"rust-analyzer"_s);
    CHECK(manager.server(u"rust-analyzer"_s) == nullptr);
    CHECK(Wait::until([&] { return Wait::gone(rust); }));
    // qmlls runs on, the same one.
    CHECK(manager.server(u"qmlls"_s) == qmlls);
    CHECK(answering(manager, u"qmlls"_s));
    CHECK(!Wait::gone(qml));
    CHECK(definitionOf(manager, u"ui/Main.qml"_s, 2, u"beta"_s).status == Status::Ok);
    CHECK_EQ(textOf(qmlPid).trimmed().toLongLong(), qml);
}

TEST(clangd_keeps_8_files_open_then_4_when_memory_is_small)
{
    const Overrides env({{"PLASMALLM_LSP_CLANGD", fake()}});
    QTemporaryDir root;
    const QDir dir(root.path());
    write(dir.filePath(u"build/compile_commands.json"_s), u"[]"_s);
    for (int n = 0; n < 9; ++n) {
        write(dir.filePath(u"f%1.cpp"_s.arg(n)), u"int beta() { return 1; }\nint main() { return beta(); }\n"_s);
    }
    const Wait::Memory plenty(16 * 1024);
    Manager manager(root.path(), quick());
    for (int n = 0; n < 9; ++n) {
        CHECK(definitionOf(manager, u"f%1.cpp"_s.arg(n), 2, u"beta"_s).status == Status::Ok);
    }
    QJsonObject open = askFake(manager, u"fake/open"_s, u"clangd"_s).toObject();
    CHECK_EQ(open.size(), 8);
    CHECK(!open.contains(QUrl::fromLocalFile(dir.filePath(u"f0.cpp"_s)).toString()));
    CHECK(open.contains(QUrl::fromLocalFile(dir.filePath(u"f8.cpp"_s)).toString()));
    {
        // Memory small: the next file opened closes those used longest ago
        // down to 4.
        const Wait::Memory small(4 * 1024);
        CHECK(definitionOf(manager, u"f0.cpp"_s, 2, u"beta"_s).status == Status::Ok);
        open = askFake(manager, u"fake/open"_s, u"clangd"_s).toObject();
        CHECK_EQ(open.size(), 4);
        for (const QString &kept : {u"f0.cpp"_s, u"f6.cpp"_s, u"f7.cpp"_s, u"f8.cpp"_s}) {
            CHECK(open.contains(QUrl::fromLocalFile(dir.filePath(kept)).toString()));
        }
    }
}

TEST(one_heavy_server_at_a_time_when_memory_is_small)
{
    const Wait::Memory small(4 * 1024);
    Project first;
    Project second;
    write(first.file(u"ui/Main.qml"_s), u"int beta = 1\nbeta\n"_s);
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}, {"PLASMALLM_LSP_QMLLS", fake()}});
    Manager one(first.path(), quick());
    Manager two(second.path(), quick());
    CHECK_EQ(definitionOf(one, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    // qmlls isn't heavy: starting it stops nothing.
    CHECK(definitionOf(one, u"ui/Main.qml"_s, 2, u"beta"_s).status == Status::Ok);
    CHECK(answering(one, u"rust-analyzer"_s));
    // The second folder's rust-analyzer starting stops the first's, which
    // nothing waits for; qmlls isn't heavy, and runs on.
    CHECK_EQ(definitionOf(two, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    CHECK(Wait::until([&] { return stopped(one, u"rust-analyzer"_s); }));
    CHECK(answering(one, u"qmlls"_s));
    // Asked again, the first starts again, and the second stops.
    CHECK_EQ(definitionOf(one, u"src/main.rs"_s, 3, u"alpha"_s).text, alphaDefined);
    CHECK(Wait::until([&] { return stopped(two, u"rust-analyzer"_s); }));
}

TEST(a_heavy_server_something_waits_for_runs_on)
{
    const Wait::Memory small(4 * 1024);
    Project first;
    Project second;
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake({u"--slow-answers"_s, u"600"_s})}});
    Manager one(first.path(), quick());
    Manager two(second.path(), quick());
    CHECK_EQ(definitionOf(one, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    // The first is asked again, and the second starts while it answers.
    Answer waited;
    one.definition(u"src/main.rs"_s, 3, u"alpha"_s, 0, into(waited));
    CHECK_EQ(definitionOf(two, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    CHECK(Wait::until([&] { return waited.calls > 0; }));
    CHECK_EQ(waited.text, alphaDefined);
    CHECK(answering(one, u"rust-analyzer"_s));
}

TEST(with_memory_enough_heavy_servers_run_side_by_side)
{
    const Wait::Memory plenty(16 * 1024);
    Project first;
    Project second;
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Manager one(first.path(), quick());
    Manager two(second.path(), quick());
    CHECK_EQ(definitionOf(one, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    CHECK_EQ(definitionOf(two, u"src/main.rs"_s, 2, u"alpha"_s).text, alphaDefined);
    Wait::forMs(300);
    CHECK(answering(one, u"rust-analyzer"_s));
    CHECK(answering(two, u"rust-analyzer"_s));
}

TEST(one_heavy_server_of_a_kind_in_a_repositorys_worktrees)
{
    const Wait::Memory plenty(16 * 1024);
    // The project in git, a worktree of it beside it, and a clone.
    Project project;
    write(project.file(u"ui/Main.qml"_s), u"int beta = 1\nbeta\n"_s);
    write(project.file(u"build/compile_commands.json"_s), u"[]"_s);
    write(project.file(u"c/beta.cpp"_s), u"int beta() { return 1; }\nint main() { return beta(); }\n"_s);
    QTemporaryDir beside;
    const QString coop = QDir(beside.path()).filePath(u"coop"_s);
    const QString clone = QDir(beside.path()).filePath(u"clone"_s);
    CHECK(git(project.path(), {u"init"_s, u"-q"_s, u"-b"_s, u"main"_s}));
    CHECK(git(project.path(), {u"add"_s, u"."_s}));
    CHECK(git(project.path(), {u"commit"_s, u"-q"_s, u"-m"_s, u"first"_s}));
    CHECK(git(project.path(), {u"worktree"_s, u"add"_s, u"-q"_s, u"-b"_s, u"coop"_s, coop}));
    CHECK(git(beside.path(), {u"clone"_s, u"-q"_s, project.path(), clone}));
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}, {"PLASMALLM_LSP_QMLLS", fake()}, {"PLASMALLM_LSP_CLANGD", fake()}});
    Manager main(project.path(), quick());
    Manager worktree(coop, quick());
    Manager cloned(clone, quick());
    CHECK(definitionOf(main, u"c/beta.cpp"_s, 2, u"beta"_s).status == Status::Ok);
    CHECK(definitionOf(main, u"src/main.rs"_s, 2, u"alpha"_s).status == Status::Ok);
    CHECK(definitionOf(main, u"ui/Main.qml"_s, 2, u"beta"_s).status == Status::Ok);
    // The clone is another repository: side by side.
    CHECK(definitionOf(cloned, u"src/main.rs"_s, 2, u"alpha"_s).status == Status::Ok);
    Wait::forMs(300);
    CHECK(answering(main, u"rust-analyzer"_s));
    // The worktree's starting stops the main one's, which nothing waits
    // for; clangd is another kind, qmlls isn't heavy, and the clone's is
    // another repository's.
    CHECK(definitionOf(worktree, u"src/main.rs"_s, 2, u"alpha"_s).status == Status::Ok);
    CHECK(Wait::until([&] { return stopped(main, u"rust-analyzer"_s); }));
    CHECK(answering(main, u"clangd"_s));
    CHECK(answering(main, u"qmlls"_s));
    CHECK(answering(cloned, u"rust-analyzer"_s));
    CHECK(answering(worktree, u"rust-analyzer"_s));
    // Asked again, the main one starts again, and the worktree's stops.
    CHECK(definitionOf(main, u"src/main.rs"_s, 3, u"alpha"_s).status == Status::Ok);
    CHECK(Wait::until([&] { return stopped(worktree, u"rust-analyzer"_s); }));
    CHECK(answering(cloned, u"rust-analyzer"_s));
}

TEST(rust_analyzer_says_its_macros_are_off_when_it_finds_nothing)
{
    const Wait::Memory small(4 * 1024);
    Project project;
    const Overrides env({{"PLASMALLM_LSP_RUST_ANALYZER", fake()}});
    Manager manager(project.path(), quick());
    // `a` is defined by no `fn`: the fake finds nothing.
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 2, u"a"_s).text,
             u"rust-analyzer found no definition there. Macros and build scripts are off on this computer to save memory, so what they generate isn't "
             u"known. It reads only its own language's code, so ask code_map, which matches names across languages."_s);
    // Found, it says nothing of them.
    CHECK_EQ(definitionOf(manager, u"src/main.rs"_s, 3, u"alpha"_s).text, alphaDefined);
}
