// The language servers of one project folder, for the agent's
// go_to_definition, find_references and find_implementations
// (docs/lsp-tools.md, slice 3 and "Implementations"): which
// server serves a file, showing it the file, asking, and the answer as the
// tool's text.
//
// The promise the app relies on: each question's Done is called exactly
// once, never before definition(), references() or implementations() has
// returned, and
// within about a minute (Timing::readyWaitMs, then answerWaitMs), whatever
// happens: a crash, stopAll(), or the manager being deleted (then with
// Error). Done is always called from the event loop, on its own, so it may
// do anything, the manager's deletion included.
//
// On the window's thread only, like the Servers it owns.

#pragma once

#include "answers.h"
#include "server.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <memory>

class QTimer;

namespace Lsp
{

struct ServerKind;

class Manager : public QObject
{
    Q_OBJECT

public:
    // Ok: the answer. StillLoading: the server is still reading the
    // project; asking again in a minute is right, so it's no error.
    // NoServer: none serves this file, or it can't here; the text says
    // why, and the app falls back to code_map by name. Error: the text says
    // what went wrong.
    enum class Status { Ok, Error, NoServer, StillLoading };
    using Done = std::function<void(Status status, const QString &text)>;
    // The same, with the places the answer points at (absolute paths,
    // 1-based lines and columns; none when the server found nothing), for
    // blast_radius's checks (docs/blast-radius.md, slice 2). An answer
    // given while the server was still reading the project comes as
    // StillLoading, with its places, since what it hadn't read may be
    // missing. The promise is Done's.
    using PlacesDone = std::function<void(Status status, const QList<Answers::Place> &places, const QString &text)>;

    // The one manager of this folder, made on first asking, so two tabs on
    // one folder share its servers. The last holder letting go stops them.
    // The folder is written out in full first.
    static std::shared_ptr<Manager> shared(const QString &root);

    // Its own, not shared: for the tests, with their short times.
    explicit Manager(const QString &root, const Timing &timing = Timing(), QObject *parent = nullptr);
    // Its servers are killed at once, and what still waits is told
    // (Error), from the event loop.
    ~Manager() override;

    // The folder, written out in full.
    QString root() const
    {
        return m_root;
    }

    // The server for this file, if it can be reached here: "clangd",
    // "rust-analyzer", "qmlls", "godot", or empty.
    QString serverFor(const QString &path) const;
    // Those that can be reached here, for offering the tools at all.
    QStringList available() const;
    // The same, for a tool's description: "C++ (clangd), Rust
    // (rust-analyzer)".
    QString languages() const;

    // path: from the project folder (or absolute, inside it). line: 1-based.
    // name: the thing as written on that line; column (1-based, UTF-16) is
    // used in its place when given (> 0).
    void definition(const QString &path, int line, const QString &name, int column, Done done);
    void references(const QString &path, int line, const QString &name, int column, Done done);
    // What implements it: a class's subclasses, a virtual function's
    // overrides, a trait's impls. NoServer, saying so, from a server that
    // doesn't answer this (ServerKind::answersImplementations, or its own
    // answer to `initialize`), so the app falls back to code_map's
    // "Extended by", by name.
    void implementations(const QString &path, int line, const QString &name, int column, Done done);
    // definition(), answered with its places.
    void definitionPlaces(const QString &path, int line, const QString &name, int column, PlacesDone done);

    // A file changed on disk (AgentSession's fileChanged): the running
    // servers are told, so their index of it doesn't go stale. The file
    // asked about is always checked against the disk anyway.
    void fileChanged(const QString &path);
    // Files changed by commands, which fileChanged doesn't hear of: those
    // git lists (tracked, or new and not ignored) that were written since
    // `since`, told to the running servers as fileChanged would. In the
    // background; nothing at all while no server runs.
    void sweep(const QDateTime &since);

    // Every server killed at once (the app quitting), and what waits for
    // them told (Error). A later question starts them again.
    void stopAll();

    // As stopAll(), and the servers forgotten, so the next question sets
    // each up again from findServer(): a server keeps the command it was
    // made with, so this is how a change to that (the user's thread share,
    // or switch) reaches one already running. With an id ("clangd"), that
    // kind's only: switching clangd off needn't make rust-analyzer read the
    // whole project again.
    void restartServers(const QString &id = QString());
    // restartServers() for every folder's manager (the app's settings are
    // for all of them).
    static void restartAllServers(const QString &id = QString());

    // The server of a kind, once something has asked for it, or null. For
    // the tests and for a status line.
    Server *server(const QString &id) const;

Q_SIGNALS:
    // A server has gone, for the app's log: stopped (idle, stopAll()) or
    // crashed. id: as serverFor() says it. why: "rust-analyzer crashed".
    // stderrTail: the last lines it wrote to stderr (at most
    // Server::EndedTailLines), or empty. From the event loop, after what
    // waited for it was dealt with. Not from the destructor. Don't delete
    // the manager from inside it: let go of it later.
    void serverEnded(const QString &id, const QString &why, const QString &stderrTail);

private:
    enum class Query { Definition, References, Implementations };
    struct Call {
        Query query = Query::Definition;
        Done done;
        PlacesDone placesDone;
        const ServerKind *kind = nullptr;
        QString path; // absolute
        QString shown; // as the agent sees it: from the project folder
        int line = 0; // 1-based
        QString name;
        int column = 0; // 1-based; worked out from name if not given
        int givenColumn = 0;
        // The file as read for finding the column: shown to the server as
        // it was read.
        QString text;
        qint64 size = -1;
        qint64 modified = -1;
        QTimer *timer = nullptr;
        bool asked = false;
        int ticket = 0;
    };
    struct Open {
        qint64 size = -1;
        qint64 modified = -1;
        int version = 1;
        quint64 used = 0;
    };
    struct Running {
        const ServerKind *kind = nullptr;
        Server *server = nullptr;
        int generation = 0; // the server's, when `open` was last true
        QHash<QString, Open> open; // by absolute path
        QString unseen; // Found::unseen, said when it finds nothing
    };

    QString m_root;
    Timing m_timing;
    // The git repository its folder is in (Git::placeOf), or empty: one
    // heavy server of a kind runs in all its worktrees at a time.
    QString m_repository;
    std::map<int, Call> m_calls; // each question whose Done is owed
    int m_nextCall = 1;
    std::map<QString, Running> m_running; // by kind id
    quint64 m_uses = 0;
    QSet<QString> m_changed; // waiting for the changes timer
    QTimer *m_changesTimer = nullptr;
    bool m_sweeping = false;

    void ask(Query query, const QString &path, int line, const QString &name, int column, Done done, PlacesDone placesDone = {});
    Status prepare(Call &call, QString *why) const;
    Status readFile(Call &call, QString *why) const;
    Running &runningFor(const ServerKind *kind);
    void advance(const QString &id);
    void stopServers(const QString &id);
    void makeRoomFor(const ServerKind *kind);
    void askNow(int id);
    bool showFile(Running &running, Call &call, QString *why);
    void answered(int id, const QJsonValue &result);
    void refused(int id, int code, const QString &message);
    void timedOut(int id);
    void finish(int id, Status status, const QString &text, const QList<Answers::Place> &places = {});
    void sendChanges();
    QString stillLoading(const Running &running) const;
};

}
