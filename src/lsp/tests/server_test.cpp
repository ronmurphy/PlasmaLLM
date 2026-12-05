// A Server against tests/fake_lsp.py, with short times: starting on the
// first request, readiness, the polite stop, the idle timer, crashes, and
// that nothing is left running.

#include "check.h"
#include "connection.h"
#include "server.h"
#include "wait.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUrl>

#include <memory>

using namespace Qt::StringLiterals;
using Lsp::Server;
using State = Lsp::Server::State;

namespace
{

Lsp::Timing quick()
{
    Lsp::Timing timing;
    timing.earliestReadyMs = 150;
    timing.settleMs = 80;
    timing.startTimeoutMs = 800;
    // Long enough not to stop a server a test is still watching load; the
    // idle tests set their own.
    timing.idleMs = 5000;
    timing.shutdownMs = 300;
    timing.exitMs = 300;
    timing.crashWindowMs = 1500;
    timing.refusedMs = 200;
    return timing;
}

Lsp::Timing quickToIdle()
{
    Lsp::Timing timing = quick();
    timing.idleMs = 400;
    return timing;
}

Lsp::ServerSpec fakeSpec(const QStringList &extra = {})
{
    Lsp::ServerSpec spec;
    spec.name = u"fake"_s;
    spec.program = Wait::python();
    spec.arguments = Wait::fakeArguments(extra);
    return spec;
}

struct Reply {
    bool done = false;
    int calls = 0;
    QJsonValue result;
    int code = 0;
    QString message;
};

int put(Server &server, const QString &method, const QJsonValue &params, Reply &reply)
{
    return server.request(
        method,
        params,
        [&reply](const QJsonValue &result) {
            reply.done = true;
            ++reply.calls;
            reply.result = result;
        },
        [&reply](int code, const QString &message) {
            reply.done = true;
            ++reply.calls;
            reply.code = code;
            reply.message = message;
        });
}

Reply putAndWait(Server &server, const QString &method, const QJsonValue &params = QJsonObject(), int ms = 5000)
{
    Reply reply;
    put(server, method, params, reply);
    CHECK(Wait::until([&reply] { return reply.done; }, ms));
    return reply;
}

// The lines a fake wrote with --log-file or --count-file.
QStringList linesOf(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll()).split(u'\n', Qt::SkipEmptyParts);
}

QJsonObject didOpen()
{
    const QJsonObject document{{u"uri"_s, u"file:///a.rs"_s}, {u"languageId"_s, u"rust"_s}, {u"version"_s, 1}, {u"text"_s, u"fn a() {}"_s}};
    return QJsonObject{{u"textDocument"_s, document}};
}

// An error handler that asks again, as a manager retrying might.
Lsp::Server::ErrorHandler retryInto(Server &server, Reply &retry, bool &failed)
{
    return [&server, &retry, &failed](int, const QString &) {
        failed = true;
        put(server, u"fake/echo"_s, QJsonObject(), retry);
    };
}

// Counts ended() and keeps the last reason and stderr.
struct Ended {
    int count = 0;
    QString why;
    QString tail;
    explicit Ended(Server &server)
    {
        QObject::connect(&server, &Server::ended, &server, [this](const QString &reason, const QString &errorTail) {
            ++count;
            why = reason;
            tail = errorTail;
        });
    }
};

}

TEST(a_server_starts_on_its_first_request_and_answers)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quick());
    QList<State> states;
    QObject::connect(&server, &Server::stateChanged, &server, [&states](State state) {
        states.append(state);
    });
    CHECK(server.state() == State::Stopped);
    const Reply reply = putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 1}});
    CHECK_EQ(reply.calls, 1);
    CHECK_EQ(reply.result.toObject().value(u"x").toInt(), 1);
    CHECK(states.size() >= 2 && states.at(0) == State::Starting && states.at(1) == State::Loading);
    CHECK(server.processId() > 0);
    CHECK(server.capabilities().value(u"definitionProvider").toBool());
}

TEST(initialize_says_what_this_client_needs)
{
    QTemporaryDir root;
    Lsp::ServerSpec spec = fakeSpec();
    spec.initializationOptions = QJsonObject{{u"checkOnSave"_s, false}};
    Server server(spec, root.path(), quick());
    const QJsonObject params = putAndWait(server, u"fake/initparams"_s).result.toObject();
    CHECK_EQ(params.value(u"processId").toInteger(), QCoreApplication::applicationPid());
    const QString uri = QUrl::fromLocalFile(root.path()).toString();
    CHECK_EQ(params.value(u"rootUri").toString(), uri);
    CHECK_EQ(params.value(u"workspaceFolders").toArray().at(0).toObject().value(u"uri").toString(), uri);
    const QJsonObject capabilities = params.value(u"capabilities").toObject();
    CHECK_EQ(capabilities.value(u"general").toObject().value(u"positionEncodings").toArray(), QJsonArray{u"utf-16"_s});
    CHECK(capabilities.value(u"window").toObject().value(u"workDoneProgress").toBool());
    CHECK(capabilities.value(u"experimental").toObject().value(u"serverStatusNotification").toBool());
    CHECK(capabilities.value(u"textDocument").toObject().contains(u"references"_s));
    CHECK(capabilities.value(u"textDocument").toObject().value(u"implementation").toObject().value(u"linkSupport").toBool());
    CHECK_EQ(params.value(u"initializationOptions").toObject(), spec.initializationOptions);
}

TEST(what_is_asked_before_initialize_is_answered_waits_in_order)
{
    QTemporaryDir root;
    Server server(fakeSpec({u"--slow-init"_s, u"300"_s}), root.path(), quick());
    const QJsonObject document{{u"uri"_s, u"file:///a.rs"_s}, {u"languageId"_s, u"rust"_s}, {u"version"_s, 1}, {u"text"_s, u"fn a() {}"_s}};
    // A notification alone doesn't start it; the request after it does.
    server.notify(u"textDocument/didOpen"_s, QJsonObject{{u"textDocument"_s, document}});
    CHECK(server.state() == State::Stopped);
    Reply echo;
    put(server, u"fake/echo"_s, QJsonObject(), echo);
    CHECK(server.state() == State::Starting);
    const QJsonArray received = putAndWait(server, u"fake/received"_s).result.toArray();
    CHECK(echo.done);
    CHECK_EQ(received,
             (QJsonArray{u"initialize"_s, u"initialized"_s, u"textDocument/didOpen"_s, u"fake/echo"_s, u"fake/received"_s}));
}

TEST(a_quiet_server_is_ready_after_a_moment)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quick());
    QElapsedTimer clock;
    clock.start();
    putAndWait(server, u"fake/echo"_s);
    // Answering already, but not yet taken as ready: a server that reports
    // its loading needs a moment to begin doing so.
    CHECK(server.state() == State::Loading);
    CHECK(Wait::until([&] { return server.state() == State::Ready; }));
    CHECK(clock.elapsed() >= 140);
    CHECK(server.busyWith().isEmpty());
}

TEST(a_server_reporting_work_is_loading_until_it_ends)
{
    QTemporaryDir root;
    Server server(fakeSpec({u"--progress"_s, u"600"_s}), root.path(), quick());
    QElapsedTimer clock;
    clock.start();
    putAndWait(server, u"fake/echo"_s);
    CHECK(Wait::until([&] { return server.busyWith().contains(u"indexing"_s); }));
    CHECK_EQ(server.busyWith(), u"indexing: 12/80 (45 %)"_s);
    Wait::forMs(250);
    CHECK(server.state() == State::Loading);
    CHECK(Wait::until([&] { return server.state() == State::Ready; }));
    CHECK(clock.elapsed() >= 600);
}

TEST(rust_analyzers_word_on_being_idle_is_taken)
{
    QTemporaryDir root;
    Server server(fakeSpec({u"--status"_s, u"500"_s}), root.path(), quick());
    QElapsedTimer clock;
    clock.start();
    putAndWait(server, u"fake/echo"_s);
    CHECK(Wait::until([&] { return server.busyWith() == u"loading the workspace"_s; }));
    Wait::forMs(200);
    CHECK(server.state() == State::Loading);
    CHECK(Wait::until([&] { return server.state() == State::Ready; }));
    CHECK(clock.elapsed() >= 500);
}

TEST(new_work_makes_a_ready_server_loading_again)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quick());
    putAndWait(server, u"fake/echo"_s);
    CHECK(Wait::until([&] { return server.state() == State::Ready; }));
    putAndWait(server, u"fake/progress"_s, QJsonObject{{u"ms"_s, 300}});
    CHECK(Wait::until([&] { return server.state() == State::Loading; }));
    CHECK(Wait::until([&] { return server.state() == State::Ready; }));
}

TEST(an_idle_server_is_stopped_politely)
{
    QTemporaryDir root;
    const QString log = root.filePath(u"log"_s);
    Server server(fakeSpec({u"--log-file"_s, log}), root.path(), quickToIdle());
    Ended ended(server);
    putAndWait(server, u"fake/echo"_s);
    const qint64 pid = server.processId();
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 3000));
    CHECK_EQ(ended.count, 1);
    CHECK_EQ(ended.why, u"fake was stopped after 0.4 s unused"_s);
    CHECK(ended.tail.isEmpty());
    const QStringList said = linesOf(log);
    CHECK(said.size() >= 2 && said.at(said.size() - 2) == u"shutdown"_s && said.last() == u"exit"_s);
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_server_isnt_idle_while_a_request_waits)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quickToIdle());
    Reply held;
    put(server, u"fake/hold"_s, QJsonObject(), held);
    Wait::forMs(1000); // two and a half idle times
    CHECK(server.state() == State::Ready || server.state() == State::Loading);
    putAndWait(server, u"fake/release"_s);
    CHECK(held.done);
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 3000));
}

TEST(a_server_ignoring_shutdown_is_killed)
{
    QTemporaryDir root;
    const QString log = root.filePath(u"log"_s);
    Server server(fakeSpec({u"--ignore-shutdown"_s, u"--log-file"_s, log}), root.path(), quick());
    Ended ended(server);
    putAndWait(server, u"fake/echo"_s);
    const qint64 pid = server.processId();
    QElapsedTimer clock;
    clock.start();
    server.stop();
    CHECK(server.state() == State::Stopping);
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
    // shutdown unanswered for 0.3 s, then exit ignored for 0.3 s.
    CHECK(clock.elapsed() >= 550);
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
    CHECK_EQ(ended.count, 1);
    CHECK_EQ(ended.why, u"fake was stopped"_s);
    CHECK(linesOf(log).contains(u"exit"_s));
}

TEST(a_request_while_stopping_starts_it_again)
{
    QTemporaryDir root;
    const QString count = root.filePath(u"count"_s);
    Server server(fakeSpec({u"--count-file"_s, count}), root.path(), quick());
    putAndWait(server, u"fake/echo"_s);
    const int generation = server.generation();
    const qint64 first = server.processId();
    server.stop();
    CHECK_EQ(server.generation(), generation + 1);
    const Reply again = putAndWait(server, u"fake/echo"_s, QJsonObject{{u"again"_s, true}});
    CHECK(again.result.toObject().value(u"again").toBool());
    CHECK_EQ(linesOf(count).size(), 2);
    CHECK(server.processId() != first);
    CHECK_EQ(server.generation(), generation + 1);
}

TEST(after_a_crash_the_next_request_starts_it_again)
{
    QTemporaryDir root;
    const QString count = root.filePath(u"count"_s);
    Server server(fakeSpec({u"--count-file"_s, count}), root.path(), quick());
    Ended ended(server);
    putAndWait(server, u"fake/echo"_s);
    const int generation = server.generation();
    const Reply crashed = putAndWait(server, u"fake/abort"_s);
    CHECK_EQ(crashed.code, Lsp::Connection::ConnectionClosed);
    CHECK_EQ(crashed.message, u"fake crashed"_s);
    CHECK(Wait::until([&] { return ended.count == 1; }));
    CHECK_EQ(ended.why, u"fake crashed"_s);
    CHECK(server.state() == State::Stopped);
    CHECK_EQ(server.generation(), generation + 1);
    CHECK(putAndWait(server, u"fake/echo"_s).message.isEmpty());
    CHECK_EQ(linesOf(count).size(), 2);
}

TEST(ended_passes_on_the_end_of_its_stderr)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quick());
    Ended ended(server);
    QString said;
    for (int n = 1; n <= 30; ++n) {
        said += u"E: line %1\n"_s.arg(n);
    }
    putAndWait(server, u"fake/stderr"_s, QJsonObject{{u"text"_s, said}});
    putAndWait(server, u"fake/abort"_s);
    CHECK(Wait::until([&] { return ended.count == 1; }));
    CHECK_EQ(ended.why, u"fake crashed"_s);
    const QStringList lines = ended.tail.split(u'\n');
    CHECK_EQ(lines.size(), Server::EndedTailLines);
    CHECK_EQ(lines.first(), u"E: line 11"_s);
    CHECK_EQ(lines.last(), u"E: line 30"_s);
}

TEST(two_crashes_close_together_fail_it_for_a_while)
{
    QTemporaryDir root;
    const QString count = root.filePath(u"count"_s);
    Server server(fakeSpec({u"--crash-on-init"_s, u"--count-file"_s, count}), root.path(), quick());
    const Reply first = putAndWait(server, u"fake/echo"_s);
    CHECK_EQ(first.message, u"fake crashed"_s);
    CHECK(server.state() == State::Stopped);
    putAndWait(server, u"fake/echo"_s);
    CHECK(server.state() == State::Failed);
    // Why, with the last of what it wrote to stderr.
    CHECK(server.failure().startsWith(u"fake crashed\n"_s));
    CHECK(server.failure().contains(u"boom: crashed on initialize"_s));
    // While Failed, a request fails at once (though not before request()
    // returns), and nothing is started.
    Reply refused;
    put(server, u"fake/echo"_s, QJsonObject(), refused);
    CHECK(!refused.done);
    CHECK(Wait::until([&] { return refused.done; }, 200));
    CHECK_EQ(refused.message, server.failure());
    CHECK_EQ(linesOf(count).size(), 2);
    // A while later it may be tried again.
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 3000));
    putAndWait(server, u"fake/echo"_s);
    CHECK_EQ(linesOf(count).size(), 3);
}

TEST(initialize_unanswered_in_time_counts_as_a_crash)
{
    QTemporaryDir root;
    Server server(fakeSpec({u"--no-init"_s}), root.path(), quick());
    const Reply reply = putAndWait(server, u"fake/echo"_s);
    CHECK_EQ(reply.message, u"fake didn't answer within 0.8 s of starting"_s);
    CHECK(server.state() == State::Stopped);
}

TEST(initialize_refused_says_why)
{
    QTemporaryDir root;
    Server server(fakeSpec({u"--refuse-init"_s}), root.path(), quick());
    const Reply reply = putAndWait(server, u"fake/echo"_s);
    CHECK_EQ(reply.message, u"fake refused to start: no compile_commands.json"_s);
    CHECK(server.state() == State::Stopped);
}

TEST(kill_fails_what_waits_and_stops_at_once)
{
    QTemporaryDir root;
    const QString pidFile = root.filePath(u"pid"_s);
    Server server(fakeSpec({u"--slow-init"_s, u"3000"_s, u"--pid-file"_s, pidFile}), root.path(), quick());
    Ended ended(server);
    Reply waiting;
    put(server, u"fake/echo"_s, QJsonObject(), waiting);
    CHECK(Wait::until([&] { return !linesOf(pidFile).isEmpty(); }));
    const qint64 pid = linesOf(pidFile).first().toLongLong();
    server.kill();
    CHECK(waiting.done);
    CHECK_EQ(waiting.message, u"fake was stopped"_s);
    CHECK(server.state() == State::Stopped);
    CHECK_EQ(ended.count, 1);
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_retry_during_a_kill_fails_and_starts_nothing)
{
    QTemporaryDir root;
    const QString count = root.filePath(u"count"_s);
    Server server(fakeSpec({u"--count-file"_s, count}), root.path(), quick());
    putAndWait(server, u"fake/echo"_s);
    // A request the server is still working on, told by the connection as
    // it closes.
    Reply retry;
    bool failed = false;
    server.request(u"fake/hold"_s, QJsonObject(), nullptr, retryInto(server, retry, failed));
    server.kill();
    CHECK(failed);
    CHECK(Wait::until([&] { return retry.done; }));
    CHECK_EQ(retry.message, u"fake was stopped"_s);
    Wait::forMs(300);
    CHECK(server.state() == State::Stopped);
    CHECK_EQ(server.processId(), 0);
    CHECK_EQ(linesOf(count).size(), 1);
    // Once kill() is over, a request starts it as usual.
    CHECK(putAndWait(server, u"fake/echo"_s).message.isEmpty());
    CHECK_EQ(linesOf(count).size(), 2);
}

TEST(a_retry_during_a_kill_while_starting_starts_nothing)
{
    QTemporaryDir root;
    const QString count = root.filePath(u"count"_s);
    Server server(fakeSpec({u"--slow-init"_s, u"3000"_s, u"--count-file"_s, count}), root.path(), quick());
    // A request still queued, told by the server itself.
    Reply retry;
    bool failed = false;
    server.request(u"fake/echo"_s, QJsonObject(), nullptr, retryInto(server, retry, failed));
    CHECK(Wait::until([&] { return linesOf(count).size() == 1; }));
    server.kill();
    CHECK(failed);
    CHECK(Wait::until([&] { return retry.done; }));
    CHECK_EQ(retry.message, u"fake was stopped"_s);
    Wait::forMs(300);
    CHECK(server.state() == State::Stopped);
    CHECK_EQ(linesOf(count).size(), 1);
}

TEST(dropping_documents_queued_to_be_shown_changes_the_generation)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quick());
    const int generation = server.generation();
    server.notify(u"textDocument/didOpen"_s, didOpen());
    server.kill();
    CHECK(server.state() == State::Stopped);
    CHECK(server.generation() != generation);
}

TEST(what_is_shown_while_failed_reaches_the_next_start)
{
    QTemporaryDir root;
    Server server(fakeSpec(), root.path(), quick());
    putAndWait(server, u"fake/abort"_s);
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
    putAndWait(server, u"fake/abort"_s);
    CHECK(Wait::until([&] { return server.state() == State::Failed; }));
    // Shown in the generation after the crash, so nothing will show it
    // again: it must wait for the next start.
    const int generation = server.generation();
    server.notify(u"textDocument/didOpen"_s, didOpen());
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 3000));
    CHECK_EQ(server.generation(), generation);
    const QJsonArray received = putAndWait(server, u"fake/received"_s).result.toArray();
    CHECK(received.contains(QJsonValue(u"textDocument/didOpen"_s)));
}

TEST(stop_while_starting_fails_what_waits)
{
    QTemporaryDir root;
    Server server(fakeSpec({u"--slow-init"_s, u"3000"_s}), root.path(), quick());
    Reply waiting;
    put(server, u"fake/echo"_s, QJsonObject(), waiting);
    server.stop();
    CHECK(waiting.done);
    CHECK_EQ(waiting.message, u"fake was stopped"_s);
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
}

TEST(deleting_a_server_stops_its_process)
{
    QTemporaryDir root;
    auto server = std::make_unique<Server>(fakeSpec(), root.path(), quick());
    putAndWait(*server, u"fake/echo"_s);
    const qint64 pid = server->processId();
    CHECK(pid > 0);
    server.reset();
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_handler_may_delete_its_server)
{
    QTemporaryDir root;
    auto *server = new Server(fakeSpec(), root.path(), quick());
    putAndWait(*server, u"fake/echo"_s);
    const qint64 pid = server->processId();
    bool called = false;
    server->request(
        u"fake/echo"_s,
        QJsonObject(),
        [&called, server](const QJsonValue &) {
            called = true;
            delete server;
        },
        nullptr);
    CHECK(Wait::until([&] { return called; }));
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_handler_may_delete_its_server_as_it_stops_starting)
{
    QTemporaryDir root;
    const QString pidFile = root.filePath(u"pid"_s);
    auto *server = new Server(fakeSpec({u"--slow-init"_s, u"3000"_s, u"--pid-file"_s, pidFile}), root.path(), quick());
    bool called = false;
    server->request(
        u"fake/echo"_s,
        QJsonObject(),
        nullptr,
        [&called, server](int, const QString &) {
            called = true;
            delete server;
        });
    CHECK(Wait::until([&] { return !linesOf(pidFile).isEmpty(); }));
    const qint64 pid = linesOf(pidFile).first().toLongLong();
    server->stop();
    CHECK(called);
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_server_on_a_port_is_stopped_and_its_editor_stays)
{
    QTemporaryDir project;
    Wait::FakeGodot godot(project.path());
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.port = godot.port;
    Server server(spec, project.path(), quick());
    Ended ended(server);
    CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 2}}).result.toObject().value(u"x").toInt(), 2);
    CHECK_EQ(server.processId(), 0);
    server.stop();
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
    CHECK_EQ(ended.why, u"Godot was stopped"_s);
    // Only our connection went: the editor is still running.
    CHECK(godot.process.state() == QProcess::Running);
}

TEST(a_godot_with_another_project_open_is_refused)
{
    // Godot's editor answers about the project it has open, whatever it's
    // asked, so another one's is a refusal that names it.
    QTemporaryDir mine;
    QTemporaryDir theirs;
    Wait::FakeGodot godot(theirs.path());
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.port = godot.port;
    Server server(spec, mine.path(), quick());
    Ended ended(server);
    const Reply reply = putAndWait(server, u"fake/echo"_s);
    CHECK_EQ(reply.message,
             u"Godot has another project open (%1), not this one: open this project in the Godot editor, or close the other one"_s.arg(
                 QDir::toNativeSeparators(theirs.path())));
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 2000));
    CHECK_EQ(ended.why, reply.message);
    // Only our connection went: the editor is still running.
    CHECK(godot.process.state() == QProcess::Running);
}

TEST(a_godot_with_this_project_open_through_a_link_answers)
{
    // The project asked about through a link is the one Godot has open.
    QTemporaryDir real;
    QTemporaryDir links;
    const QString link = links.filePath(u"project"_s);
    CHECK(QFile::link(real.path(), link));
    Wait::FakeGodot godot(real.path());
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.port = godot.port;
    Server server(spec, link, quick());
    CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 3}}).result.toObject().value(u"x").toInt(), 3);
    CHECK(server.state() == State::Loading || server.state() == State::Ready);
}

TEST(a_refusal_isnt_counted_as_a_crash)
{
    // Godot with another project open, asked again and again: the refusal
    // each time, and never held for the crash window, so opening the right
    // project there works from the next question.
    QTemporaryDir mine;
    QTemporaryDir theirs;
    Wait::FakeGodot godot(theirs.path());
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.port = godot.port;
    Lsp::Timing timing = quick();
    timing.refusedMs = 200;
    timing.crashWindowMs = 60 * 1000;
    Server server(spec, mine.path(), timing);
    for (int i = 0; i < 3; ++i) {
        const Reply reply = putAndWait(server, u"fake/echo"_s);
        CHECK(reply.message.startsWith(u"Godot has another project open"_s));
        CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 2000));
    }
}

TEST(an_editor_opened_after_a_refusal_answers_at_once)
{
    // Nothing on the port: the editor isn't open. Then it opens there.
    QTemporaryDir project;
    QTcpServer probe;
    CHECK(probe.listen(QHostAddress::LocalHost));
    const quint16 port = probe.serverPort();
    probe.close();
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.port = port;
    Lsp::Timing timing = quick();
    timing.refusedMs = 200;
    timing.crashWindowMs = 60 * 1000;
    Server server(spec, project.path(), timing);
    for (int i = 0; i < 2; ++i) {
        CHECK(putAndWait(server, u"fake/echo"_s).message.startsWith(u"couldn't connect to 127.0.0.1:%1"_s.arg(port)));
    }
    QProcess godot;
    godot.start(Wait::python(), Wait::fakeArguments({u"--port"_s, QString::number(port), u"--project"_s, project.path()}));
    CHECK(Wait::until([&] { return godot.canReadLine(); }));
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }, 2000));
    CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 4}}).result.toObject().value(u"x").toInt(), 4);
    godot.kill();
    godot.waitForFinished(1000);
}

// The fake playing a Godot started without its editor: it listens on the
// port in place of "{port}" after `listenAfterMs`, says it's stopped politely
// in `termFile`, and counts its starts in `countFile`.
Lsp::ServerSpec listening(const QString &countFile, const QString &termFile, int listenAfterMs = 0)
{
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.program = Wait::python();
    spec.arguments = Wait::fakeArguments({u"--port"_s, u"{port}"_s, u"--count-file"_s, countFile, u"--term-file"_s, termFile, u"--listen-after"_s,
                                          QString::number(listenAfterMs)});
    spec.listens = true;
    return spec;
}

TEST(a_program_that_listens_is_started_and_asked_on_its_port)
{
    QTemporaryDir project;
    QTemporaryDir logs;
    const QString count = logs.filePath(u"count"_s);
    const QString term = logs.filePath(u"term"_s);
    Lsp::ServerSpec spec = listening(count, term, 1200);
    spec.environment = {{u"PLASMALLM_FAKE_SETTINGS"_s, u"/tmp/godot-settings"_s}};
    Server server(spec, project.path(), quick());
    Ended ended(server);
    // Its port opens after its start's time to answer (0.8 s): that counts
    // from then.
    CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 5}}).result.toObject().value(u"x").toInt(), 5);
    CHECK_EQ(linesOf(count).size(), 1);
    CHECK_EQ(putAndWait(server, u"fake/env"_s, QJsonObject{{u"name"_s, u"PLASMALLM_FAKE_SETTINGS"_s}}).result.toString(), u"/tmp/godot-settings"_s);
    // The program's own, not a port's.
    const qint64 pid = server.processId();
    CHECK(pid > 0);
    // Stopped politely: asked as a program is, since Godot ignores `exit`.
    server.stop();
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
    CHECK_EQ(ended.why, u"Godot was stopped"_s);
    CHECK_EQ(linesOf(term), QStringList{u"term"_s});
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(the_users_editor_is_asked_first_and_ours_started_without_it)
{
    QTemporaryDir project;
    QTemporaryDir other;
    QTemporaryDir logs;
    const QString count = logs.filePath(u"count"_s);
    {
        // The editor has this folder open: it's asked, and nothing started.
        Wait::FakeGodot editor(project.path());
        Lsp::ServerSpec spec = listening(count, logs.filePath(u"term"_s));
        spec.port = editor.port;
        Server server(spec, project.path(), quick());
        CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 1}}).result.toObject().value(u"x").toInt(), 1);
        CHECK_EQ(server.processId(), 0);
        CHECK(linesOf(count).isEmpty());
    }
    {
        // Another folder open there: ours, and the editor stays.
        Wait::FakeGodot editor(other.path());
        Lsp::ServerSpec spec = listening(count, logs.filePath(u"term"_s));
        spec.port = editor.port;
        Server server(spec, project.path(), quick());
        Ended ended(server);
        CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 2}}).result.toObject().value(u"x").toInt(), 2);
        CHECK(server.processId() > 0);
        CHECK_EQ(linesOf(count).size(), 1);
        // The editor's refusal wasn't told as an end.
        CHECK_EQ(ended.count, 0);
        server.stop();
        CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
        CHECK(editor.process.state() == QProcess::Running);
    }
    // No editor at all: ours. Once that's stopped, an editor opened on the
    // port is asked first again.
    QTcpServer probe;
    CHECK(probe.listen(QHostAddress::LocalHost));
    const quint16 port = probe.serverPort();
    probe.close();
    Lsp::ServerSpec spec = listening(count, logs.filePath(u"term"_s));
    spec.port = port;
    Server server(spec, project.path(), quick());
    CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 3}}).result.toObject().value(u"x").toInt(), 3);
    CHECK(server.processId() > 0);
    CHECK_EQ(linesOf(count).size(), 2);
    server.stop();
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
    QProcess editor;
    editor.start(Wait::python(), Wait::fakeArguments({u"--port"_s, QString::number(port), u"--project"_s, project.path()}));
    CHECK(Wait::until([&] { return editor.canReadLine(); }));
    CHECK_EQ(putAndWait(server, u"fake/echo"_s, QJsonObject{{u"x"_s, 4}}).result.toObject().value(u"x").toInt(), 4);
    CHECK_EQ(server.processId(), 0);
    CHECK_EQ(linesOf(count).size(), 2);
    server.stop();
    CHECK(Wait::until([&] { return server.state() == State::Stopped; }));
    editor.kill();
    editor.waitForFinished(1000);
}

TEST(a_program_that_never_listens_or_stops_first_says_so)
{
    QTemporaryDir project;
    Lsp::Timing timing = quick();
    timing.listenWaitMs = 600;
    {
        Lsp::ServerSpec spec;
        spec.name = u"Godot"_s;
        spec.program = Wait::python();
        spec.arguments = {u"-c"_s, u"import time; print('\x1b[1mimporting\x1b[0m', flush=True); time.sleep(30)"_s};
        spec.listens = true;
        Server server(spec, project.path(), timing);
        Ended ended(server);
        Reply reply;
        put(server, u"fake/echo"_s, QJsonObject(), reply);
        CHECK(Wait::until([&] { return server.processId() > 0; }));
        const qint64 pid = server.processId();
        CHECK(Wait::until([&reply] { return reply.done; }));
        CHECK(reply.message.startsWith(u"Godot didn't listen on port "_s));
        CHECK(reply.message.endsWith(u" within 0.6 s"_s));
        CHECK(Wait::until([&] { return Wait::gone(pid); }));
        // Its log, without its colours.
        CHECK_EQ(ended.tail, u"importing"_s);
    }
    {
        Lsp::ServerSpec spec;
        spec.name = u"Godot"_s;
        spec.program = Wait::python();
        spec.arguments = {u"-c"_s, u"import sys; print('no project.godot here'); sys.exit(3)"_s};
        spec.listens = true;
        Server server(spec, project.path(), timing);
        Ended ended(server);
        CHECK_EQ(putAndWait(server, u"fake/echo"_s).message, u"Godot stopped (exit code 3)"_s);
        CHECK_EQ(ended.tail, u"no project.godot here"_s);
    }
}

TEST(a_godot_that_opens_but_never_answers_is_still_a_crash)
{
    // Twice in the crash window: held as Failed, so questions don't each
    // wait out the start's time limit.
    QTemporaryDir project;
    QProcess godot;
    godot.start(Wait::python(), Wait::fakeArguments({u"--port"_s, u"0"_s, u"--project"_s, project.path(), u"--no-init"_s}));
    CHECK(Wait::until([&] { return godot.canReadLine(); }));
    Lsp::ServerSpec spec;
    spec.name = u"Godot"_s;
    spec.port = godot.readLine().trimmed().toUShort();
    Lsp::Timing timing = quick();
    timing.refusedMs = 100;
    Server server(spec, project.path(), timing);
    for (int i = 0; i < 2; ++i) {
        CHECK_EQ(putAndWait(server, u"fake/echo"_s).message, u"Godot didn't answer within 0.8 s of starting"_s);
    }
    Wait::forMs(400);
    CHECK(server.state() == State::Failed);
    godot.kill();
    godot.waitForFinished(1000);
}
