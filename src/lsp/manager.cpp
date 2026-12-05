#include "manager.h"

#include "answers.h"
#include "connection.h"
#include "servers.h"
#include "worktrees.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace Lsp
{

// "The code changed under the question" (rust-analyzer, while loading):
// asking again is right.
static constexpr int ContentModified = -32801;
static constexpr int ServerCancelled = -32802;

static QString fullPath(const QString &root)
{
    const QFileInfo info(root);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

// What a server that couldn't answer means for the question. Godot's editor
// comes and goes, and may have another project open: that's no server for
// now rather than a fault, so the app answers with code_map instead. Nothing
// on its port means the editor isn't open (Connection's words for a port
// that refused).
static std::pair<Manager::Status, QString> notAnswering(const ServerKind &kind, const QString &why)
{
    if (kind.id != u"godot") {
        return {Manager::Status::Error, why};
    }
    static const QString refused = u"couldn't connect to "_s;
    if (why.startsWith(refused)) {
        return {Manager::Status::NoServer, u"%1's editor isn't open, or its language server is off (%2)"_s.arg(kind.name, why.mid(refused.size()))};
    }
    return {Manager::Status::NoServer, why};
}

// Why a server can't say what implements something: the app's code_map
// fallback follows it.
static QString notImplementing(const ServerKind &kind)
{
    return u"%1 doesn't answer where things are implemented"_s.arg(kind.name);
}

static QString uriOf(const QString &path)
{
    return QUrl::fromLocalFile(path).toString();
}

static qint64 modifiedMs(const QFileInfo &info)
{
    return info.lastModified().toMSecsSinceEpoch();
}

static QString seconds(int ms)
{
    return u"%1 s"_s.arg(ms / 1000.0);
}

// Each folder's manager, while someone holds it.
static QHash<QString, std::weak_ptr<Manager>> &sharedManagers()
{
    static QHash<QString, std::weak_ptr<Manager>> managers;
    return managers;
}

// Every manager there is, shared or a test's own: for the settings that are
// for all of them, and for one heavy server at a time.
static QList<Manager *> &liveManagers()
{
    static QList<Manager *> managers;
    return managers;
}

std::shared_ptr<Manager> Manager::shared(const QString &root)
{
    QHash<QString, std::weak_ptr<Manager>> &managers = sharedManagers();
    const QString folder = fullPath(root);
    if (const std::shared_ptr<Manager> kept = managers.value(folder).lock()) {
        return kept;
    }
    // Those let go of are forgotten.
    for (auto it = managers.begin(); it != managers.end();) {
        it = it->expired() ? managers.erase(it) : std::next(it);
    }
    auto made = std::make_shared<Manager>(folder);
    managers.insert(folder, made);
    return made;
}

Manager::Manager(const QString &root, const Timing &timing, QObject *parent)
    : QObject(parent)
    , m_root(fullPath(root))
    , m_timing(timing)
    , m_repository(Git::placeOf(m_root).repository)
{
    // A burst of changes (a sweep, an edit touching many files) goes to the
    // servers as one notification.
    m_changesTimer = new QTimer(this);
    m_changesTimer->setSingleShot(true);
    m_changesTimer->setInterval(100);
    connect(m_changesTimer, &QTimer::timeout, this, &Manager::sendChanges);
    liveManagers().append(this);
}

Manager::~Manager()
{
    liveManagers().removeOne(this);
    // The servers first, quietly: a Server deleted drops its handlers
    // without calling them, so the calls below are told only once.
    for (auto &entry : m_running) {
        delete entry.second.server;
    }
    m_running.clear();
    const QString why = u"The language servers of %1 were stopped"_s.arg(m_root);
    while (!m_calls.empty()) {
        finish(m_calls.begin()->first, Status::Error, why);
    }
}

QString Manager::serverFor(const QString &path) const
{
    const ServerKind *kind = kindForPath(path);
    return kind && findServer(*kind, m_root).ok() ? kind->id : QString();
}

QStringList Manager::available() const
{
    QStringList ids;
    for (const ServerKind &kind : serverKinds()) {
        if (findServer(kind, m_root).ok()) {
            ids.append(kind.id);
        }
    }
    return ids;
}

QString Manager::languages() const
{
    QStringList named;
    for (const ServerKind &kind : serverKinds()) {
        if (findServer(kind, m_root).ok()) {
            named.append(u"%1 (%2)"_s.arg(kind.language, kind.name));
        }
    }
    return named.join(u", "_s);
}

Server *Manager::server(const QString &id) const
{
    const auto it = m_running.find(id);
    return it == m_running.end() ? nullptr : it->second.server;
}

void Manager::definition(const QString &path, int line, const QString &name, int column, Done done)
{
    ask(Query::Definition, path, line, name, column, std::move(done));
}

void Manager::references(const QString &path, int line, const QString &name, int column, Done done)
{
    ask(Query::References, path, line, name, column, std::move(done));
}

void Manager::implementations(const QString &path, int line, const QString &name, int column, Done done)
{
    ask(Query::Implementations, path, line, name, column, std::move(done));
}

void Manager::definitionPlaces(const QString &path, int line, const QString &name, int column, PlacesDone done)
{
    ask(Query::Definition, path, line, name, column, Done(), std::move(done));
}

void Manager::ask(Query query, const QString &path, int line, const QString &name, int column, Done done, PlacesDone placesDone)
{
    const int id = m_nextCall++;
    Call &call = m_calls[id];
    call.query = query;
    call.done = std::move(done);
    call.placesDone = std::move(placesDone);
    call.shown = path;
    call.line = line;
    call.name = name;
    call.givenColumn = column;

    // All that can be known without the server is checked now.
    QString why;
    if (const Status status = prepare(call, &why); status != Status::Ok) {
        finish(id, status, why);
        return;
    }
    call.timer = new QTimer(this);
    call.timer->setSingleShot(true);
    connect(call.timer, &QTimer::timeout, this, [this, id]() {
        timedOut(id);
    });
    call.timer->start(m_timing.readyWaitMs);
    runningFor(call.kind);
    advance(call.kind->id);
}

Manager::Status Manager::prepare(Call &call, QString *why) const
{
    if (call.shown.trimmed().isEmpty()) {
        *why = u"Give a path, from the project folder"_s;
        return Status::Error;
    }
    const QString inside = QString(m_root + u'/');
    const QString cleaned = QDir::cleanPath(QDir::isAbsolutePath(call.shown) ? call.shown : QDir(m_root).filePath(call.shown));
    const QFileInfo info(cleaned);
    // Written out in full, so a link can't lead out of the project either.
    const QString real = info.canonicalFilePath();
    if (!cleaned.startsWith(inside) || (!real.isEmpty() && !real.startsWith(inside))) {
        *why = u"%1 is outside the project (%2)"_s.arg(call.shown, m_root);
        return Status::Error;
    }
    if (real.isEmpty() || !info.isFile()) {
        *why = u"There's no file %1 in the project"_s.arg(call.shown);
        return Status::Error;
    }
    call.path = real;
    call.shown = real.mid(inside.size());
    call.kind = kindForPath(real);
    if (!call.kind) {
        const QString extension = info.suffix();
        *why = extension.isEmpty() ? u"No language server serves files without an extension, like %1"_s.arg(call.shown)
                                   : u"No language server serves .%1 files"_s.arg(extension);
        return Status::NoServer;
    }
    if (call.query == Query::Implementations && !call.kind->answersImplementations) {
        *why = notImplementing(*call.kind);
        return Status::NoServer;
    }
    if (const Found found = findServer(*call.kind, m_root); !found.ok()) {
        *why = found.why;
        return Status::NoServer;
    }
    if (const QString missing = missingSetup(*call.kind, m_root, real); !missing.isEmpty()) {
        *why = missing;
        return Status::NoServer;
    }
    return readFile(call, why);
}

Manager::Status Manager::readFile(Call &call, QString *why) const
{
    const QFileInfo info(call.path);
    if (info.size() > Answers::MaxFileBytes) {
        *why = u"%1 is larger than %2 MiB, too large to show a language server"_s.arg(call.shown, QString::number(Answers::MaxFileBytes / (1024 * 1024)));
        return Status::Error;
    }
    QFile file(call.path);
    if (!file.open(QIODevice::ReadOnly)) {
        *why = u"Couldn't read %1: %2"_s.arg(call.shown, file.errorString());
        return Status::Error;
    }
    call.text = QString::fromUtf8(file.readAll());
    call.size = info.size();
    call.modified = modifiedMs(info);

    const QStringList lines = Answers::splitLines(call.text);
    // A last line break ends the last line; it doesn't begin another.
    const qsizetype count = lines.size() > 1 && lines.last().isEmpty() ? lines.size() - 1 : lines.size();
    if (call.line < 1 || call.line > count) {
        *why = call.line < 1 ? u"Lines count from 1"_s
                             : u"Line %1 is past the end of %2, which has %3 lines"_s.arg(QString::number(call.line), call.shown, QString::number(count));
        return Status::Error;
    }
    const QString &lineText = lines.at(call.line - 1);
    if (call.givenColumn > 0) {
        if (call.givenColumn > lineText.size() + 1) {
            *why = u"Column %1 is past the end of line %2 of %3, which reads: %4"_s.arg(QString::number(call.givenColumn),
                                                                                    QString::number(call.line),
                                                                                    call.shown,
                                                                                    lineText.trimmed());
            return Status::Error;
        }
        call.column = call.givenColumn;
        return Status::Ok;
    }
    if (call.name.trimmed().isEmpty()) {
        *why = u"Give the name as it's written on line %1, or its column"_s.arg(call.line);
        return Status::Error;
    }
    call.column = Answers::columnOf(lineText, call.name);
    if (call.column == 0) {
        *why = u"`%1` isn't on line %2 of %3, which reads: %4"_s.arg(call.name.trimmed(), QString::number(call.line), call.shown, lineText.trimmed());
        return Status::Error;
    }
    return Status::Ok;
}

Manager::Running &Manager::runningFor(const ServerKind *kind)
{
    if (const auto it = m_running.find(kind->id); it != m_running.end()) {
        return it->second;
    }
    Running &running = m_running[kind->id];
    running.kind = kind;
    const Found found = findServer(*kind, m_root);
    running.server = new Server(found.spec, m_root, m_timing, this);
    running.unseen = found.unseen;
    running.generation = running.server->generation();
    const QString id = kind->id;
    // Queued: the manager never acts inside a Server's own signals (where
    // it mustn't delete one), and sees the state as it is by then.
    connect(
        running.server,
        &Server::stateChanged,
        this,
        [this, id]() {
            advance(id);
        },
        Qt::QueuedConnection);
    connect(
        running.server,
        &Server::ended,
        this,
        [this, id](const QString &why, const QString &errorTail) {
            advance(id);
            // Last, once what waited for it is dealt with.
            Q_EMIT serverEnded(id, why, errorTail);
        },
        Qt::QueuedConnection);
    return running;
}

void Manager::advance(const QString &id)
{
    const auto it = m_running.find(id);
    if (it == m_running.end()) {
        return;
    }
    const Running &running = it->second;
    QList<int> waiting;
    for (const auto &entry : m_calls) {
        if (entry.second.kind == running.kind && !entry.second.asked) {
            waiting.append(entry.first);
        }
    }
    if (waiting.isEmpty()) {
        return;
    }
    Server *server = running.server;
    if (server->state() == Server::State::Stopped) {
        // Not started yet, or it crashed while they waited: started (again).
        // A second crash soon after makes it Failed.
        makeRoomFor(running.kind);
        server->start();
    }
    switch (server->state()) {
    case Server::State::Ready:
        for (const int call : std::as_const(waiting)) {
            askNow(call);
        }
        break;
    case Server::State::Loading:
        if (running.kind->answersWhileLoading) {
            for (const int call : std::as_const(waiting)) {
                askNow(call);
            }
        }
        break;
    case Server::State::Failed: {
        const auto [status, why] = notAnswering(*running.kind, server->failure());
        for (const int call : std::as_const(waiting)) {
            finish(call, status, why);
        }
        break;
    }
    default:
        break; // starting, stopping or loading: on its next change
    }
}

void Manager::askNow(int id)
{
    const auto it = m_calls.find(id);
    if (it == m_calls.end()) {
        return;
    }
    Call &call = it->second;
    Running &running = m_running.at(call.kind->id);
    // The changes it was told of go first, so the answer knows of them.
    if (!m_changed.isEmpty()) {
        m_changesTimer->stop();
        sendChanges();
    }
    QString why;
    if (!showFile(running, call, &why)) {
        finish(id, Status::Error, why);
        return;
    }
    QJsonObject params{
        {u"textDocument"_s, QJsonObject{{u"uri"_s, uriOf(call.path)}}},
        {u"position"_s, QJsonObject{{u"line"_s, call.line - 1}, {u"character"_s, call.column - 1}}},
    };
    QString method = u"textDocument/definition"_s;
    if (call.query == Query::References) {
        method = u"textDocument/references"_s;
        params.insert(u"context"_s, QJsonObject{{u"includeDeclaration"_s, true}});
    } else if (call.query == Query::Implementations) {
        // `true`, or its options: an older or other build may not say it.
        const QJsonValue provider = running.server->capabilities().value(u"implementationProvider");
        if (!provider.isObject() && !provider.toBool()) {
            finish(id, Status::NoServer, notImplementing(*call.kind));
            return;
        }
        method = u"textDocument/implementation"_s;
    }
    call.asked = true;
    call.timer->start(m_timing.answerWaitMs);
    QPointer<Manager> self(this);
    call.ticket = running.server->request(
        method,
        params,
        [self, id](const QJsonValue &result) {
            if (self) {
                self->answered(id, result);
            }
        },
        [self, id](int code, const QString &message) {
            if (self) {
                self->refused(id, code, message);
            }
        });
}

bool Manager::showFile(Running &running, Call &call, QString *why)
{
    Server *server = running.server;
    if (running.generation != server->generation()) {
        // What it was shown went with the server it was shown to.
        running.open.clear();
        running.generation = server->generation();
    }
    // The disk is the truth: read again if the file changed since the
    // question came.
    const QFileInfo info(call.path);
    if (info.size() != call.size || modifiedMs(info) != call.modified) {
        if (readFile(call, why) != Status::Ok) {
            return false;
        }
    }
    const QString uri = uriOf(call.path);
    auto it = running.open.find(call.path);
    if (it != running.open.end()) {
        if (it->size != call.size || it->modified != call.modified) {
            ++it->version;
            it->size = call.size;
            it->modified = call.modified;
            server->notify(u"textDocument/didChange"_s,
                           QJsonObject{
                               {u"textDocument"_s, QJsonObject{{u"uri"_s, uri}, {u"version"_s, it->version}}},
                               {u"contentChanges"_s, QJsonArray{QJsonObject{{u"text"_s, call.text}}}},
                           });
        }
    } else {
        while (!running.open.isEmpty() && running.open.size() >= openLimit(*running.kind)) {
            const auto oldest = std::min_element(running.open.begin(), running.open.end(), [](const Open &a, const Open &b) {
                return a.used < b.used;
            });
            server->notify(u"textDocument/didClose"_s, QJsonObject{{u"textDocument"_s, QJsonObject{{u"uri"_s, uriOf(oldest.key())}}}});
            running.open.erase(oldest);
        }
        Open open;
        open.size = call.size;
        open.modified = call.modified;
        it = running.open.insert(call.path, open);
        server->notify(u"textDocument/didOpen"_s,
                       QJsonObject{{u"textDocument"_s,
                                    QJsonObject{
                                        {u"uri"_s, uri},
                                        {u"languageId"_s, call.kind->languageId(QFileInfo(call.path).suffix().toLower())},
                                        {u"version"_s, open.version},
                                        {u"text"_s, call.text},
                                    }}});
    }
    it->used = ++m_uses;
    return true;
}

void Manager::answered(int id, const QJsonValue &result)
{
    const auto it = m_calls.find(id);
    if (it == m_calls.end()) {
        return;
    }
    const Call &call = it->second;
    const QString &name = call.kind->name;
    QList<Answers::Place> places;
    QString why;
    if (!Answers::placesOf(result, &places, &why)) {
        finish(id, Status::Error, u"%1's answer wasn't understood: %2"_s.arg(name, why));
        return;
    }
    const Running &running = m_running.at(call.kind->id);
    QString text = call.query == Query::Definition ? Answers::definitionText(places, m_root, name, running.unseen)
        : call.query == Query::References          ? Answers::referencesText(places, m_root, name, running.unseen)
                                                   : Answers::implementationsText(places, m_root, name, running.unseen);
    // Asked while it was still reading (clangd's index filling in): true
    // as far as it goes.
    const Server *server = running.server;
    const bool loading = server->state() == Server::State::Loading;
    if (loading) {
        text += u"\n(%1 is still reading the project (%2): what's in files it hasn't read yet may be missing.)"_s.arg(name, server->busyWith());
    }
    // Godot's references include the name where a comment mentions it
    // (seen on a Godot project's code, 2026-11-30), which a reader could take for a use.
    if (call.query == Query::References && call.kind->id == u"godot" && !places.isEmpty()) {
        text += u"\n(Godot may also list the name where a comment mentions it.)"_s;
    }
    // Places are taken as they are, so a partial answer is said to be one.
    finish(id, loading && call.placesDone ? Status::StillLoading : Status::Ok, text, places);
}

void Manager::refused(int id, int code, const QString &message)
{
    const auto it = m_calls.find(id);
    if (it == m_calls.end()) {
        return;
    }
    const QString &name = it->second.kind->name;
    if (code == ContentModified || code == ServerCancelled) {
        finish(id, Status::StillLoading, u"%1 set the question aside while it took in a change; ask again in a moment"_s.arg(name));
    } else if (code == Connection::ConnectionClosed) {
        // It crashed, was stopped, or couldn't start: the message says so.
        const auto [status, why] = notAnswering(*it->second.kind, message);
        finish(id, status, why);
    } else {
        finish(id, Status::Error, u"%1 answered with an error: %2"_s.arg(name, message));
    }
}

QString Manager::stillLoading(const Running &running) const
{
    const QString &name = running.kind->name;
    const Server::State state = running.server->state();
    if (state != Server::State::Loading && state != Server::State::Ready) {
        if (running.server->startedHere()) {
            return u"%1 is still opening this project without its editor (the first time, it imports the project's files first); ask again in a "
                   u"minute"_s.arg(name);
        }
        return u"%1 is still starting; ask again in a minute"_s.arg(name);
    }
    return u"%1 is still reading the project (%2); ask again in a minute"_s.arg(name, running.server->busyWith());
}

void Manager::timedOut(int id)
{
    const auto it = m_calls.find(id);
    if (it == m_calls.end()) {
        return;
    }
    const Call &call = it->second;
    const Running &running = m_running.at(call.kind->id);
    if (!call.asked) {
        finish(id, Status::StillLoading, stillLoading(running));
        return;
    }
    // Asked, and no answer: no longer wanted.
    running.server->cancel(call.ticket);
    if (running.server->state() == Server::State::Loading) {
        finish(id, Status::StillLoading, stillLoading(running));
    } else {
        finish(id, Status::Error, u"%1 didn't answer within %2"_s.arg(call.kind->name, seconds(m_timing.answerWaitMs)));
    }
}

void Manager::finish(int id, Status status, const QString &text, const QList<Answers::Place> &places)
{
    const auto it = m_calls.find(id);
    if (it == m_calls.end()) {
        return; // told already: only once
    }
    Done done = std::move(it->second.done);
    PlacesDone placesDone = std::move(it->second.placesDone);
    if (QTimer *timer = it->second.timer) {
        timer->stop();
        timer->deleteLater(); // it may be the one calling
    }
    m_calls.erase(it);
    // From the event loop, on its own: never before the question has
    // returned, never inside a server's handler, and fine if the manager
    // has gone by then.
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [done = std::move(done), placesDone = std::move(placesDone), status, text, places]() {
            if (done) {
                done(status, text);
            }
            if (placesDone) {
                placesDone(status, places, text);
            }
        },
        Qt::QueuedConnection);
}

void Manager::restartServers(const QString &id)
{
    stopServers(id);
    // Deleted later: a handler the kills just called may still be on the
    // stack. Its queued signals find no server by its id, or the new one,
    // which advance() treats as it should.
    for (auto it = m_running.begin(); it != m_running.end();) {
        if (!id.isEmpty() && it->first != id) {
            ++it;
            continue;
        }
        it->second.server->disconnect(this);
        it->second.server->deleteLater();
        it = m_running.erase(it);
    }
}

void Manager::restartAllServers(const QString &id)
{
    // Restarting tells nobody at once (finish() is queued), so none goes
    // meanwhile; QPointer all the same.
    QList<QPointer<Manager>> managers;
    for (Manager *manager : std::as_const(liveManagers())) {
        managers.append(manager);
    }
    for (const QPointer<Manager> &manager : std::as_const(managers)) {
        if (manager) {
            manager->restartServers(id);
        }
    }
}

void Manager::stopAll()
{
    stopServers(QString());
}

// Every server, or `id`'s, killed, and what waits for it told.
void Manager::stopServers(const QString &id)
{
    for (auto &entry : m_running) {
        if (!id.isEmpty() && entry.first != id) {
            continue;
        }
        // What it was asked is told by the server ("… was stopped").
        entry.second.server->kill();
        entry.second.open.clear();
    }
    // What waited for one to be ready.
    QList<int> waiting;
    for (const auto &entry : m_calls) {
        if (id.isEmpty() || (entry.second.kind && entry.second.kind->id == id)) {
            waiting.append(entry.first);
        }
    }
    for (const int call : std::as_const(waiting)) {
        const auto it = m_calls.find(call);
        if (it != m_calls.end()) {
            finish(call, Status::Error, u"%1 was stopped"_s.arg(it->second.kind->name));
        }
    }
}

// A heavy server about to start stops the heavy ones nothing waits for:
// - those of its own kind in the other worktrees of its git repository,
//   whatever the memory, so four worktrees never mean four rust-analyzers
//   (3.5 GB each on Kognit);
// - when memory is small, every other one: in every folder, and the other
//   heavy kind in this one.
// Politely; each starts again on its next question, so nothing is refused.
// One wanted at the same moment runs on.
void Manager::makeRoomFor(const ServerKind *kind)
{
    if (!kind->heavy) {
        return;
    }
    const bool small = smallMemory();
    for (Manager *manager : std::as_const(liveManagers())) {
        const bool sibling = manager != this && !m_repository.isEmpty() && manager->m_repository == m_repository;
        for (const auto &entry : manager->m_running) {
            const Running &other = entry.second;
            if (!other.kind->heavy || (manager == this && other.kind == kind)) {
                continue;
            }
            if (!small && !(sibling && other.kind == kind)) {
                continue;
            }
            const Server::State state = other.server->state();
            if (state != Server::State::Starting && state != Server::State::Loading && state != Server::State::Ready) {
                continue;
            }
            const bool wanted = std::any_of(manager->m_calls.cbegin(), manager->m_calls.cend(), [&other](const auto &call) {
                return call.second.kind == other.kind;
            });
            if (!wanted) {
                other.server->stop();
            }
        }
    }
}

void Manager::fileChanged(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::isAbsolutePath(path) ? path : QDir(m_root).filePath(path));
    const QString real = QFileInfo(cleaned).canonicalFilePath();
    // A file deleted has no full name left; its own will do.
    const QString full = real.isEmpty() ? cleaned : real;
    if (!full.startsWith(QString(m_root + u'/'))) {
        return;
    }
    bool told = false;
    for (auto &entry : m_running) {
        Running &running = entry.second;
        const Server::State state = running.server->state();
        if (state != Server::State::Loading && state != Server::State::Ready) {
            continue; // it reads the disk when it starts
        }
        told = true;
        if (running.generation != running.server->generation()) {
            continue;
        }
        const auto it = running.open.find(full);
        if (it == running.open.end()) {
            continue;
        }
        // Open in it: its new text now, so what it knows of the file is
        // never older than the disk. Closed if it can't be read.
        const QFileInfo info(full);
        QFile file(full);
        const QString uri = uriOf(full);
        if (info.isFile() && info.size() <= Answers::MaxFileBytes && file.open(QIODevice::ReadOnly)) {
            ++it->version;
            it->size = info.size();
            it->modified = modifiedMs(info);
            running.server->notify(u"textDocument/didChange"_s,
                                   QJsonObject{
                                       {u"textDocument"_s, QJsonObject{{u"uri"_s, uri}, {u"version"_s, it->version}}},
                                       {u"contentChanges"_s, QJsonArray{QJsonObject{{u"text"_s, QString::fromUtf8(file.readAll())}}}},
                                   });
        } else {
            running.server->notify(u"textDocument/didClose"_s, QJsonObject{{u"textDocument"_s, QJsonObject{{u"uri"_s, uri}}}});
            running.open.erase(it);
        }
    }
    if (told) {
        m_changed.insert(full);
        m_changesTimer->start();
    }
}

void Manager::sendChanges()
{
    QStringList paths(m_changed.cbegin(), m_changed.cend());
    m_changed.clear();
    paths.sort();
    QJsonArray changes;
    for (const QString &path : std::as_const(paths)) {
        // 2 changed, 3 deleted: a new file is read as a changed one.
        changes.append(QJsonObject{{u"uri"_s, uriOf(path)}, {u"type"_s, QFileInfo::exists(path) ? 2 : 3}});
    }
    if (changes.isEmpty()) {
        return;
    }
    for (auto &entry : m_running) {
        Server *server = entry.second.server;
        if (server->state() == Server::State::Loading || server->state() == Server::State::Ready) {
            server->notify(u"workspace/didChangeWatchedFiles"_s, QJsonObject{{u"changes"_s, changes}});
        }
    }
}

void Manager::sweep(const QDateTime &since)
{
    const bool running = std::any_of(m_running.cbegin(), m_running.cend(), [](const auto &entry) {
        const Server::State state = entry.second.server->state();
        return state == Server::State::Loading || state == Server::State::Ready;
    });
    if (m_sweeping || !running) {
        return;
    }
    m_sweeping = true;
    auto *git = new QProcess(this);
    const qint64 sinceMs = since.toMSecsSinceEpoch();
    const auto done = [this, git]() {
        m_sweeping = false;
        git->disconnect(this);
        git->deleteLater();
    };
    connect(git, &QProcess::finished, this, [this, git, sinceMs, done](int code, QProcess::ExitStatus status) {
        const QByteArray listed = git->readAllStandardOutput();
        done();
        if (status != QProcess::NormalExit || code != 0) {
            return; // not a git project: commands' changes go unheard there
        }
        const QDir dir(m_root);
        for (const QByteArray &name : listed.split('\0')) {
            if (name.isEmpty()) {
                continue;
            }
            const QString path = dir.filePath(QString::fromUtf8(name));
            if (const QFileInfo info(path); info.isFile() && modifiedMs(info) >= sinceMs) {
                fileChanged(path);
            }
        }
    });
    connect(git, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            done();
        }
    });
    // Tracked files, and new ones that aren't ignored, as git status
    // would see them; -z ends each name with a NUL, so odd names come
    // through whole.
    git->start(u"git"_s, {u"-C"_s, m_root, u"ls-files"_s, u"--cached"_s, u"--others"_s, u"--exclude-standard"_s, u"-z"_s});
}

}
