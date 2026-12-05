// A Connection against tests/fake_lsp.py, over its stdin and stdout and over
// a port: answers, errors, the server's own requests, broken streams,
// crashes, and that nothing is left running.

#include "check.h"
#include "connection.h"
#include "wait.h"

#include <QDir>
#include <QJsonArray>
#include <QProcess>
#include <QTcpServer>
#include <QTemporaryDir>

#include <memory>

using namespace Qt::StringLiterals;
using Lsp::Connection;

namespace
{

// What came back for one request.
struct Answer {
    bool done = false;
    int calls = 0; // how many times a handler was called: must be 1
    QJsonValue result;
    int code = 0;
    QString message;
};

void ask(Connection &connection, const QString &method, const QJsonValue &params, Answer &answer)
{
    connection.request(
        method,
        params,
        [&answer](const QJsonValue &result) {
            answer.done = true;
            ++answer.calls;
            answer.result = result;
        },
        [&answer](int code, const QString &message) {
            answer.done = true;
            ++answer.calls;
            answer.code = code;
            answer.message = message;
        });
}

// Asks and waits for the answer.
Answer askAndWait(Connection &connection, const QString &method, const QJsonValue &params = QJsonValue(QJsonValue::Undefined))
{
    Answer answer;
    ask(connection, method, params, answer);
    CHECK(Wait::until([&answer] { return answer.done; }));
    return answer;
}

void startFake(Connection &connection, const QStringList &extra = {})
{
    connection.startProcess(Wait::python(), Wait::fakeArguments(extra), QDir::tempPath());
}

// Counts closed() and keeps the last reason.
struct Closed {
    int count = 0;
    QString why;
    explicit Closed(Connection &connection)
    {
        QObject::connect(&connection, &Connection::closed, &connection, [this](const QString &reason) {
            ++count;
            why = reason;
        });
    }
};

}

TEST(an_answer_comes_back_to_its_request)
{
    Connection connection;
    startFake(connection);
    // Asked before the server has even started: it waits, then goes.
    const QJsonObject params{{u"text"_s, u"Grüße – ✓"_s}, {u"n"_s, 42}};
    const Answer answer = askAndWait(connection, u"fake/echo"_s, params);
    CHECK_EQ(answer.calls, 1);
    CHECK_EQ(answer.result.toObject(), params);
    CHECK(connection.isOpen());
    CHECK(connection.processId() > 0);
}

TEST(answers_out_of_order_reach_the_right_requests)
{
    Connection connection;
    startFake(connection);
    Answer held;
    Answer released;
    ask(connection, u"fake/hold"_s, QJsonObject(), held);
    ask(connection, u"fake/release"_s, QJsonObject(), released);
    CHECK(Wait::until([&] { return held.done && released.done; }));
    CHECK_EQ(held.result.toString(), u"held"_s);
    CHECK_EQ(released.result.toString(), u"released"_s);
}

TEST(an_error_answer_reaches_the_error_handler)
{
    Connection connection;
    startFake(connection);
    const Answer answer = askAndWait(connection, u"fake/fail"_s, QJsonObject{{u"code"_s, -32801}, {u"message"_s, u"content modified"_s}});
    CHECK_EQ(answer.calls, 1);
    CHECK_EQ(answer.code, -32801);
    CHECK_EQ(answer.message, u"content modified"_s);
}

TEST(notifications_written_at_once_all_arrive_in_order)
{
    Connection connection;
    QList<int> ticks;
    QObject::connect(&connection, &Connection::notification, &connection, [&ticks](const QString &method, const QJsonValue &params) {
        if (method == u"fake/tick") {
            ticks.append(params.toObject().value(u"n").toInt());
        }
    });
    startFake(connection);
    const Answer answer = askAndWait(connection, u"fake/burst"_s, QJsonObject{{u"count"_s, 200}});
    CHECK_EQ(answer.result.toInt(), 200);
    // The notifications came before the answer, in the same write.
    CHECK_EQ(ticks.size(), 200);
    bool inOrder = true;
    for (int n = 0; n < ticks.size(); ++n) {
        inOrder = inOrder && ticks.at(n) == n;
    }
    CHECK(inOrder);
}

TEST(a_message_written_in_pieces_arrives_whole)
{
    Connection connection;
    startFake(connection);
    const Answer answer = askAndWait(connection, u"fake/split"_s, QJsonObject());
    CHECK_EQ(answer.result.toString(), u"whole – in pieces"_s);
}

TEST(the_servers_own_requests_are_answered)
{
    Connection connection;
    const QJsonObject settings{{u"checkOnSave"_s, false}};
    connection.setSettings(QJsonObject{{u"rust-analyzer"_s, settings}});
    const QJsonArray folders{QJsonObject{{u"uri"_s, u"file:///home/x/project"_s}, {u"name"_s, u"project"_s}}};
    connection.setWorkspaceFolders(folders);
    startFake(connection);
    const QJsonObject said = askAndWait(connection, u"fake/ask"_s, QJsonObject()).result.toObject();

    // One answer per item, in order: the section we have, then null for one
    // we don't and for an item naming none.
    CHECK_EQ(said.value(u"workspace/configuration").toObject().value(u"result").toArray(),
             (QJsonArray{settings, QJsonValue(QJsonValue::Null), QJsonValue(QJsonValue::Null)}));
    CHECK_EQ(said.value(u"workspace/workspaceFolders").toObject().value(u"result").toArray(), folders);
    // Noted, with a null result (present, not left out).
    for (const QString &method : {u"window/workDoneProgress/create"_s, u"client/registerCapability"_s, u"workspace/inlayHint/refresh"_s}) {
        const QJsonObject answer = said.value(method).toObject();
        CHECK(answer.contains(u"result"_s));
        CHECK(answer.value(u"result").isNull());
    }
    CHECK_EQ(said.value(u"workspace/applyEdit").toObject().value(u"result").toObject().value(u"applied"), QJsonValue(false));
    CHECK_EQ(said.value(u"window/showDocument").toObject().value(u"result").toObject().value(u"success"), QJsonValue(false));
    // One nobody knows gets an error, not silence.
    CHECK_EQ(said.value(u"nobody/knows").toObject().value(u"error").toObject().value(u"code").toInt(), -32601);
}

TEST(the_servers_stderr_is_kept)
{
    Connection connection;
    startFake(connection);
    askAndWait(connection, u"fake/stderr"_s, QJsonObject{{u"text"_s, u"E: can't find compile_commands.json\n"_s}});
    CHECK(Wait::until([&] { return connection.errorTail().contains(u"compile_commands.json"_s); }));
}

TEST(a_crash_fails_each_waiting_request_once)
{
    Connection connection;
    Closed closed(connection);
    startFake(connection);
    Answer held;
    ask(connection, u"fake/hold"_s, QJsonObject(), held);
    Answer abort;
    ask(connection, u"fake/abort"_s, QJsonObject(), abort);
    CHECK(Wait::until([&] { return closed.count > 0; }));
    Wait::forMs(100);
    CHECK_EQ(held.calls, 1);
    CHECK_EQ(held.code, Connection::ConnectionClosed);
    CHECK_EQ(abort.calls, 1);
    CHECK_EQ(closed.count, 1);
    CHECK(closed.why.contains(u"crashed"_s));
    CHECK(connection.isClosed());
}

TEST(an_exit_code_is_reported)
{
    Connection connection;
    Closed closed(connection);
    startFake(connection);
    connection.request(u"fake/exit"_s, QJsonObject{{u"code"_s, 3}}, nullptr, nullptr);
    CHECK(Wait::until([&] { return closed.count > 0; }));
    CHECK(closed.why.contains(u"exit code 3"_s));
}

TEST(a_program_that_isnt_there_closes_with_why)
{
    Connection connection;
    Closed closed(connection);
    Answer answer;
    ask(connection, u"initialize"_s, QJsonObject(), answer);
    connection.startProcess(u"/nonexistent/clangd"_s, {}, QDir::tempPath());
    CHECK(Wait::until([&] { return closed.count > 0 && answer.done; }));
    CHECK(closed.why.contains(u"couldn't start /nonexistent/clangd"_s));
    CHECK_EQ(answer.code, Connection::ConnectionClosed);
    CHECK_EQ(closed.count, 1);
}

TEST(a_request_after_closing_fails_later_not_at_once)
{
    Connection connection;
    startFake(connection);
    askAndWait(connection, u"fake/echo"_s, QJsonObject());
    connection.close();
    Answer answer;
    ask(connection, u"fake/echo"_s, QJsonObject(), answer);
    CHECK(!answer.done); // not before request() returned
    CHECK(Wait::until([&] { return answer.done; }));
    CHECK_EQ(answer.code, Connection::ConnectionClosed);
}

TEST(close_stops_the_server_and_what_it_started)
{
    Connection connection;
    Closed closed(connection);
    startFake(connection);
    const qint64 child = askAndWait(connection, u"fake/spawn"_s, QJsonObject()).result.toObject().value(u"pid").toInteger();
    const qint64 server = connection.processId();
    CHECK(child > 0);
    CHECK(!Wait::gone(child));
    connection.close(u"stopped by the test"_s);
    CHECK_EQ(closed.count, 1);
    CHECK_EQ(closed.why, u"stopped by the test"_s);
    CHECK(Wait::until([&] { return Wait::gone(server) && Wait::gone(child); }));
}

TEST(deleting_a_connection_stops_its_server)
{
    QTemporaryDir dir;
    const QString pidFile = dir.filePath(u"fake.pid"_s);
    auto connection = std::make_unique<Connection>();
    startFake(*connection, {u"--pid-file"_s, pidFile});
    askAndWait(*connection, u"fake/echo"_s, QJsonObject());
    QFile file(pidFile);
    CHECK(file.open(QIODevice::ReadOnly));
    const qint64 pid = file.readAll().toLongLong();
    CHECK(pid > 0);
    connection.reset();
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_handler_may_delete_its_connection)
{
    auto *connection = new Connection;
    startFake(*connection);
    const qint64 pid = [&] {
        askAndWait(*connection, u"fake/echo"_s, QJsonObject());
        return connection->processId();
    }();
    bool called = false;
    connection->request(
        u"fake/burst"_s,
        QJsonObject{{u"count"_s, 3}},
        [&called, connection](const QJsonValue &) {
            called = true;
            delete connection;
        },
        nullptr);
    CHECK(Wait::until([&] { return called; }));
    CHECK(Wait::until([&] { return Wait::gone(pid); }));
}

TEST(a_body_that_isnt_json_closes_the_connection)
{
    Connection connection;
    Closed closed(connection);
    startFake(connection);
    connection.request(u"fake/notjson"_s, QJsonObject(), nullptr, nullptr);
    CHECK(Wait::until([&] { return closed.count > 0; }));
    CHECK(closed.why.contains(u"isn't JSON"_s));
}

TEST(a_server_writing_its_log_to_stdout_closes_the_connection)
{
    Connection connection;
    Closed closed(connection);
    startFake(connection);
    connection.request(u"fake/garbage"_s, QJsonObject(), nullptr, nullptr);
    CHECK(Wait::until([&] { return closed.count > 0; }));
    CHECK(closed.why.contains(u"isn't a language-server message"_s));
}

TEST(cancel_drops_a_requests_handlers)
{
    Connection connection;
    startFake(connection);
    Answer held;
    const int id = connection.request(
        u"fake/hold"_s,
        QJsonObject(),
        [&held](const QJsonValue &) {
            ++held.calls;
        },
        [&held](int, const QString &) {
            ++held.calls;
        });
    connection.cancel(id);
    // The fake still answers it after this one; the answer is dropped.
    askAndWait(connection, u"fake/release"_s, QJsonObject());
    Wait::forMs(100);
    CHECK_EQ(held.calls, 0);
}

TEST(over_a_port_as_godot_with_its_project_said_first)
{
    QTemporaryDir project;
    Wait::FakeGodot godot(project.path());
    CHECK(godot.port > 0);

    Connection connection;
    QString saidProject;
    bool saidBeforeAnswer = false;
    Answer initialized;
    QObject::connect(&connection, &Connection::notification, &connection, [&](const QString &method, const QJsonValue &params) {
        if (method == u"gdscript_client/changeWorkspace") {
            saidProject = params.toObject().value(u"path").toString();
            saidBeforeAnswer = !initialized.done;
        }
    });
    connection.connectToPort(u"127.0.0.1"_s, godot.port);
    ask(connection, u"initialize"_s, QJsonObject(), initialized);
    CHECK(Wait::until([&] { return initialized.done; }));
    CHECK(initialized.result.toObject().contains(u"capabilities"_s));
    CHECK_EQ(saidProject, project.path());
    CHECK(saidBeforeAnswer);
    CHECK_EQ(askAndWait(connection, u"fake/split"_s, QJsonObject()).result.toString(), u"whole – in pieces"_s);
    CHECK_EQ(connection.processId(), 0);
}

TEST(a_port_with_nothing_listening_closes_with_why)
{
    // A port that was free a moment ago.
    QTcpServer probe;
    CHECK(probe.listen(QHostAddress::LocalHost));
    const quint16 port = probe.serverPort();
    probe.close();

    Connection connection;
    Closed closed(connection);
    Answer answer;
    ask(connection, u"initialize"_s, QJsonObject(), answer);
    connection.connectToPort(u"127.0.0.1"_s, port);
    CHECK(Wait::until([&] { return closed.count > 0 && answer.done; }));
    CHECK(closed.why.startsWith(u"couldn't connect to 127.0.0.1:%1"_s.arg(port)));
    CHECK_EQ(answer.code, Connection::ConnectionClosed);
}

TEST(a_godot_closing_its_end_closes_the_connection)
{
    QTemporaryDir project;
    Wait::FakeGodot godot(project.path());
    Connection connection;
    Closed closed(connection);
    connection.connectToPort(u"127.0.0.1"_s, godot.port);
    askAndWait(connection, u"initialize"_s, QJsonObject());
    // The editor quits.
    godot.process.kill();
    CHECK(Wait::until([&] { return closed.count > 0; }));
    CHECK(closed.why.contains(u"closed the connection"_s));
    CHECK_EQ(closed.count, 1);
}
