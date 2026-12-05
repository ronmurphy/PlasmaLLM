// blast_radius in the app (docs/blast-radius.md, slice 3): the code map is
// kept as it was when each turn started, and when the turn ends the check
// (src/blast/) compares it with the map as it is now. The chat shows what
// may be broken, or "No issues found for blast radius"; nothing after a turn
// that changed no code. When something is found the agent hears it too, as a
// message from Plasma LLM, at most once per message from a person, and each
// finding at most once in a chat, so it can't loop. The agent's
// blast_radius tool asks the same at any time, since the turn's start, the
// chat's, or a git commit. On the card, the user can mark a finding as not
// a problem: it isn't shown or told again in that project.

#include "agentsession.h"
#include "blast/blast.h"
#include "blast/confirm.h"
#include "codemap/codemap.h"
#include "lsp/manager.h"
#include "mcpserver.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUuid>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
// How the app's messages start; the chat shows them as Plasma LLM's
// (MessageDelegate's fromApp), as adminrestart.cpp's are.
const QString FromApp = u"[From Plasma LLM] "_s;

// The findings (Blast::Finding::key) the user marked as not a problem, by
// project folder. GenericDataLocation, as chats.json: all the window's tabs
// share it.
QString notAProblemPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/blast-not-a-problem.json"_s;
}

// The most kept for a project; the oldest go first.
constexpr qsizetype MaxNotAProblem = 500;

QJsonObject loadNotAProblem()
{
    QFile file(notAProblemPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

QSet<QString> markedNotAProblem(const QString &root)
{
    QSet<QString> keys;
    for (const QJsonValue &key : loadNotAProblem().value(root).toArray()) {
        keys.insert(key.toString());
    }
    return keys;
}

void setNotAProblem(const QString &root, const QString &key, bool on)
{
    QJsonObject all = loadNotAProblem();
    QJsonArray keys = all.value(root).toArray();
    for (qsizetype i = keys.size() - 1; i >= 0; --i) {
        if (keys.at(i).toString() == key) {
            keys.removeAt(i);
        }
    }
    if (on) {
        keys.append(key);
    }
    while (keys.size() > MaxNotAProblem) {
        keys.removeFirst();
    }
    if (keys.isEmpty()) {
        all.remove(root);
    } else {
        all.insert(root, keys);
    }
    const QString path = notAProblemPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(all).toJson(QJsonDocument::Indented));
        file.commit();
    }
}

// Takes out what the user marked as not a problem; how many it took.
int leaveOutNotAProblem(Blast::Report &report, const QString &root)
{
    if (report.findings.isEmpty()) {
        return 0;
    }
    const QSet<QString> marked = markedNotAProblem(root);
    return int(report.findings.removeIf([&marked](const Blast::Finding &finding) {
        return marked.contains(finding.key());
    }));
}

// The findings as the card shows them (ChatModel::appendBlast).
QVariantList cardFindings(const Blast::Report &report, const QString &root)
{
    QVariantList out;
    for (const Blast::Finding &finding : report.findings) {
        out.append(QVariantMap{
            {u"path"_s, QDir(root).filePath(finding.rel)},
            {u"rel"_s, finding.rel},
            {u"line"_s, finding.line},
            {u"name"_s, finding.name},
            {u"reason"_s, finding.reason},
            {u"how"_s, finding.how.isEmpty() ? u"by name"_s : finding.how},
            {u"key"_s, finding.key()},
            {u"notAProblem"_s, false},
        });
    }
    return out;
}

// The lines around a finding, from the file as it is now, for a device,
// which can't open the computer's files: {first, lines}, or nothing.
QJsonObject codeAround(const QString &path, int line)
{
    constexpr int Around = 2;
    constexpr qsizetype MaxLine = 200;
    QFile file(path);
    if (line <= 0 || file.size() > 4 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const int first = qMax(1, line - Around);
    QJsonArray lines;
    int at = 0;
    while (!file.atEnd() && at < line + Around) {
        const QByteArray raw = file.readLine();
        if (++at < first) {
            continue;
        }
        QString text = QString::fromUtf8(raw);
        while (text.endsWith(u'\n') || text.endsWith(u'\r')) {
            text.chop(1);
        }
        lines.append(text.size() > MaxLine ? QString(text.left(MaxLine) + u'…') : text);
    }
    if (at < line) {
        return {}; // the file is shorter now
    }
    return QJsonObject{{u"first"_s, first}, {u"lines"_s, lines}};
}

// The card as devices get it (docs/companion-protocol.md, "blast_radius's
// card"): the window's, without the computer's paths, with the code.
QJsonObject deviceCard(const QString &sessionId, const QString &text, const QVariantList &findings, const QString &told)
{
    QJsonArray out;
    for (const QVariant &value : findings) {
        const QVariantMap finding = value.toMap();
        QJsonObject entry{
            {u"rel"_s, finding.value(u"rel"_s).toString()},
            {u"line"_s, finding.value(u"line"_s).toInt()},
            {u"name"_s, finding.value(u"name"_s).toString()},
            {u"reason"_s, finding.value(u"reason"_s).toString()},
            {u"how"_s, finding.value(u"how"_s).toString()},
            {u"key"_s, finding.value(u"key"_s).toString()},
            {u"notAProblem"_s, finding.value(u"notAProblem"_s).toBool()},
        };
        const QJsonObject code = codeAround(finding.value(u"path"_s).toString(), finding.value(u"line"_s).toInt());
        if (!code.isEmpty()) {
            entry.insert(u"code"_s, code);
        }
        out.append(entry);
    }
    return QJsonObject{
        {u"sessionId"_s, sessionId},
        {u"id"_s, QString(u"plasmallm-blast-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces))},
        {u"text"_s, text},
        {u"told"_s, told},
        {u"findings"_s, out},
    };
}

// The card's text, in the window and on devices: its heading first, then a
// line per finding (as BlastCard.qml and DroidACP read it), so the note on
// which worktree comes last, with the other notes.
QString cardText(const Blast::Report &report)
{
    const QString text = report.text();
    if (report.note.isEmpty() || !text.startsWith(QString(report.note + u'\n'))) {
        return text;
    }
    return text.mid(report.note.size() + 1) + u'\n' + report.note;
}

// The note for a folder no map was read in at the turn's start, so checked
// against its last commit: `note` says which worktree (Git::Picked::note).
QString sinceLastCommit(const QString &note)
{
    const QString where = note.isEmpty() ? u"In the project's folder"_s : note.endsWith(u'.') ? note.chopped(1) : note;
    return where + u", since its last commit, as this turn's start wasn't read there."_s;
}

// A language server already running checks what it can (confirm.h, which
// starts none); `done` gets the report as it left it, perhaps right away.
void confirmThen(const std::shared_ptr<Lsp::Manager> &lsp, Blast::Report report, std::function<void(Blast::Report)> done)
{
    if (!lsp || report.findings.isEmpty()) {
        done(std::move(report));
        return;
    }
    // The manager is kept until the answer, which comes from the event loop.
    Blast::confirm(std::move(report), lsp.get(), [lsp, done](Blast::Report checked) {
        done(std::move(checked));
    });
}

// The report as Markdown for a chat message: the findings as a list, the
// counts and what changed as paragraphs of their own.
QString asMarkdown(const Blast::Report &report)
{
    QStringList lines = report.text().split(u'\n');
    // Which worktree, first and on its own (Blast::Report::note).
    if (!report.note.isEmpty() && lines.size() > 1 && lines.first() == report.note) {
        lines.removeFirst();
        Blast::Report rest = report;
        rest.note.clear();
        return report.note + u"\n\n"_s + asMarkdown(rest);
    }
    if (lines.size() < 3) {
        return lines.join(u"\n\n"_s);
    }
    QStringList out{lines.first(), QString()};
    bool listed = true;
    for (qsizetype i = 1; i + 1 < lines.size(); ++i) {
        const bool note = lines.at(i).startsWith(u'(');
        if (note && listed) {
            out.append(QString()); // "(and 3 more …)" isn't a finding
        }
        listed = !note;
        out.append(note ? lines.at(i) : QString(u"- "_s + lines.at(i)));
    }
    out << QString() << lines.last();
    return out.join(u'\n');
}
}

void AgentSession::setUpBlast()
{
    connect(this, &AgentSession::statusChanged, this, [this] {
        if (m_status == Prompting && !m_blastTurnOpen) {
            blastTurnStarted();
        } else if (m_status != Prompting) {
            m_blastTurnOpen = false; // also when the agent ended without a turn's end
        }
        // What the agent should hear goes when it can take it; after the
        // user's own messages, and before a wake or notes.
        if (m_status == Ready && !m_blastMessage.isEmpty()) {
            QTimer::singleShot(0, this, &AgentSession::deliverBlast);
        }
    });
    connect(this, &AgentSession::turnFinished, this, &AgentSession::blastTurnEnded);
    // What was found, told and kept belongs to the chat.
    connect(this, &AgentSession::sessionChanged, this, [this] {
        m_blastChatStart.reset();
        m_blastToldKeys.clear();
        m_blastToldSinceUser = false;
        m_blastMessage.clear();
    });
}

void AgentSession::blastTurnStarted()
{
    m_blastTurnOpen = true;
    ++m_blastTurn;
    m_blastBefore.reset();
    m_blastEndedEarly = false;
    if (!m_turnByApp) {
        m_blastToldSinceUser = false; // a person wrote: the agent may hear again
    }
    // The folder the agent works in: the tab's, or the worktree of it the
    // agent last worked in (Git::Tracker). Others it works in this turn are
    // checked against their last commit (runBlastCheck).
    m_blastTab = projectFolder(m_workingDirectory);
    m_blastRoot.clear();
    m_blastNote.clear();
    m_blastMark = workPlaces().mark();
    if (!m_blastTab.isEmpty()) {
        const Git::Picked picked = pickCodeFolder({}, {});
        m_blastRoot = picked.error.isEmpty() ? picked.folder : m_blastTab;
        m_blastNote = picked.error.isEmpty() ? picked.note : QString();
    }
    // Not the app's own turns that change no code: a /compact, the tour.
    const bool tour = m_promptBlocks.at(0).toObject().value(u"text").toString().startsWith(u"[Welcome to Plasma LLM] "_s);
    if (m_blastRoot.isEmpty() || m_compacting || tour) {
        m_blastChecks = false;
        m_blastReading = false;
        answerWaitingBlastCalls();
        return;
    }
    m_blastChecks = m_blastRadius != u"off"_s;
    m_blastReading = true;
    // Read off the window's thread: usually the map kept from the last turn's
    // end, after a look at every file's size and time. An edit the agent
    // makes before this is read counts as before (docs/blast-radius.md).
    const int turn = m_blastTurn;
    const QString root = m_blastRoot;
    const QPointer<AgentSession> self(this);
    QThreadPool::globalInstance()->start([self, root, turn]() {
        std::shared_ptr<const CodeMap> map = CodeMap::shared(root);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, turn, map, root]() {
                if (!self || self->m_blastTurn != turn) {
                    return;
                }
                self->m_blastBefore = map;
                self->m_blastReading = false;
                if (!self->m_blastChatStart) {
                    self->m_blastChatStart = map;
                    self->m_blastChatStartRoot = root;
                }
                self->answerWaitingBlastCalls();
                if (std::exchange(self->m_blastEndedEarly, false)) {
                    self->runBlastCheck();
                }
            },
            Qt::QueuedConnection);
    });
}

void AgentSession::blastTurnEnded(const QString &stopReason)
{
    m_blastTurnOpen = false;
    // Only a turn that ended as it should: a stopped one may be half done.
    if (!std::exchange(m_blastChecks, false) || stopReason != u"end_turn"_s) {
        return;
    }
    if (!m_blastBefore) {
        m_blastEndedEarly = true; // checked once the start's map is read
        return;
    }
    runBlastCheck();
}

void AgentSession::runBlastCheck()
{
    const std::shared_ptr<const CodeMap> before = m_blastBefore;
    const QString root = m_blastRoot;
    const QString tab = m_blastTab;
    if (!before || root.isEmpty() || projectFolder(m_workingDirectory) != tab) {
        return;
    }
    const QString sessionId = m_sessionId;
    const QPointer<AgentSession> self(this);
    // Back on the window's thread: a language server running there checks
    // what it can, then the chat and the agent hear.
    const auto report = [self, sessionId](const QString &folder, const Blast::Report &found) {
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, sessionId, folder, found]() {
                if (!self || self->m_sessionId != sessionId || found.text().isEmpty()) {
                    return;
                }
                confirmThen(self->m_lsp.value(folder), found, [self, sessionId, folder](Blast::Report checked) {
                    if (self && self->m_sessionId == sessionId) {
                        self->blastReport(checked, folder);
                    }
                });
            },
            Qt::QueuedConnection);
    };
    const QString note = m_blastNote;
    QThreadPool::globalInstance()->start([root, before, note, report]() {
        const std::shared_ptr<const CodeMap> after = CodeMap::shared(root);
        // The same map: no file changed.
        Blast::Report found = after == before ? Blast::Report() : Blast::check(*before, *after);
        found.note = note;
        report(root, found);
    });
    // The project's other worktrees this turn worked in (edited, or went to):
    // no map was read there at its start, so each against its last commit.
    const QString repository = Git::placeOf(tab).repository;
    QStringList tops;
    for (const WorkPlaces::Place &place : workPlaces().since(m_blastMark)) {
        const Git::Place where = Git::placeOf(place.path);
        if (where.inGit() && !repository.isEmpty() && where.repository == repository && !tops.contains(where.top)) {
            tops.append(where.top);
        }
    }
    for (const QString &top : std::as_const(tops)) {
        QThreadPool::globalInstance()->start([tab, root, top, report]() {
            const Git::Picked picked = Git::pickFolder(tab, top, {}, {});
            if (!picked.error.isEmpty() || picked.folder == root) {
                return;
            }
            const std::shared_ptr<const CodeMap> now = CodeMap::shared(picked.folder);
            Blast::Report found = Blast::checkSince(picked.folder, u"HEAD"_s, *now);
            // Only gone to, nothing changed there: as quiet as the turn's own folder.
            if (found.error.isEmpty() && found.changed.isEmpty()) {
                return;
            }
            found.note = sinceLastCommit(picked.note);
            report(picked.folder, found);
        });
    }
}

void AgentSession::blastReport(const Blast::Report &checked, const QString &root)
{
    Blast::Report report = checked;
    // "Not a problem" is the project's, in any of its worktrees.
    const int marked = leaveOutNotAProblem(report, projectFolder(m_workingDirectory));
    if (report.findings.isEmpty()) {
        QString text = report.text();
        if (marked > 0) {
            text += u", leaving out %1 you marked as not a problem"_s.arg(marked);
        }
        m_chat->appendNotice(u"info"_s, text);
        appendLog(u"blast_radius: %1 after the turn"_s.arg(text));
        return;
    }
    // The agent hears only what it hasn't heard in this chat.
    Blast::Report fresh = report;
    fresh.findings.clear();
    for (const Blast::Finding &finding : report.findings) {
        if (!m_blastToldKeys.contains(finding.key())) {
            fresh.findings.append(finding);
        }
    }
    const bool tell = m_blastRadius == u"agent"_s && !fresh.findings.isEmpty() && !m_blastToldSinceUser && m_blastMessage.isEmpty();
    appendLog(u"blast_radius found %1 after the turn%2"_s.arg(QString::number(report.findings.size() + report.more),
                                                               tell ? u"; telling the agent"_s : QString()));
    // The card shows them all, and says whether the agent heard, or why not.
    const QString told = tell                              ? u"told"_s
                         : m_blastRadius != u"agent"_s     ? u"me"_s
                         : fresh.findings.isEmpty()        ? u"known"_s
                                                           : u"once"_s;
    const QVariantList findings = cardFindings(report, root);
    m_chat->appendBlast(cardText(report), findings, told);
    // Devices get it too, and one that joins later finds it in its place
    // (PhoneHost::sendLogEntry); before the message to the agent, as here.
    if (!m_sessionId.isEmpty()) {
        const QJsonObject card = deviceCard(m_sessionId, cardText(report), findings, told);
        m_sessionLog.append(QJsonObject{{u"method"_s, u"_plasmallm/blast"_s}, {u"params"_s, card}});
        Q_EMIT blastCardAdded(card);
    }
    if (!tell) {
        return;
    }
    for (const Blast::Finding &finding : std::as_const(fresh.findings)) {
        m_blastToldKeys.insert(finding.key());
    }
    m_blastToldSinceUser = true;
    const bool inDocs = std::any_of(fresh.findings.cbegin(), fresh.findings.cend(),
                                    [](const Blast::Finding &finding) { return finding.kind == Blast::Finding::Kind::InDocs; });
    // The chat folds this message to a line under the card (MessageDelegate's
    // blastTold); a reopened chat, which has no card, shows it there.
    m_blastMessage = FromApp
        + u"Plasma LLM checks what each of your turns changed (blast_radius), and found what your last turn may have "
          "broken. Sent automatically: not the user's message or approval.\n\n"_s
        + asMarkdown(fresh)
        + u"\n\nCheck each one and fix what's really broken; tell the user about any that's a false alarm. \"By name\" "
          "means it was found by matching names, so it may be wrong."_s
        + (inDocs ? u" A doc still naming something removed: update it, unless it's a record of the change."_s : QString())
        + u" You won't hear of these again in this chat, and the blast_radius tool checks again."_s;
    deliverBlast();
}

void AgentSession::deliverBlast()
{
    if (m_blastMessage.isEmpty() || m_status != Ready || m_sessionId.isEmpty() || m_queuedPrompt || m_restartPending || m_replaying
        || m_quitting) {
        return;
    }
    // A message that couldn't wait, and what the user sent while the agent
    // worked, go first; this is called again after their turn.
    if (!m_urgentText.isEmpty() || !m_waiting.isEmpty()) {
        return;
    }
    const QString text = std::exchange(m_blastMessage, QString());
    if (sendAppPrompt(text)) {
        appendLog(u"Told the agent what blast_radius found"_s);
    } else {
        m_blastMessage = text;
    }
}

void AgentSession::answerWaitingBlastCalls()
{
    for (const auto &[callId, arguments] : std::exchange(m_blastWaitingCalls, {})) {
        blastTool(callId, arguments);
    }
}

void AgentSession::blastTool(int callId, const QJsonObject &arguments)
{
    const QString tab = projectFolder(m_workingDirectory);
    if (tab.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(u"This chat has no project folder to check."_s, true));
        return;
    }
    // The tab's folder, or the worktree the agent works in or names.
    const Git::Picked picked = pickCodeFolder(arguments, {});
    if (!picked.error.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(picked.error, true));
        return;
    }
    const QString root = picked.folder;
    QString note = picked.note;
    QString since = arguments.value(u"since").toString().trimmed();
    if (since.isEmpty()) {
        since = u"turn"_s;
    }
    std::shared_ptr<const CodeMap> before;
    QString unchanged;
    if (since == u"turn"_s || since == u"chat"_s) {
        const bool turn = since == u"turn"_s;
        if (root != m_blastRoot || (!turn && m_blastChatStart && m_blastChatStartRoot != root)) {
            // No map was read in this folder at the start: its last commit.
            since = u"HEAD"_s;
            note = sinceLastCommit(picked.note);
        } else {
            before = turn ? m_blastBefore : m_blastChatStart;
            // Asked as the turn starts: answered once its map is read.
            if (!before && m_blastReading) {
                m_blastWaitingCalls.append({callId, arguments});
                return;
            }
            if (!before) {
                m_toolServer->reply(callId,
                                    McpServer::textResult(turn ? u"The code map from this turn's start is still being read: ask again in a moment."_s
                                                               : u"There's no code map from this chat's start yet: ask again in a moment."_s,
                                                          true));
                return;
            }
            unchanged = turn ? u"No code changed since this turn started."_s : u"No code changed since this chat was opened here."_s;
        }
    }
    const QPointer<AgentSession> self(this);
    const QPointer<McpServer> server = m_toolServer;
    QThreadPool::globalInstance()->start([self, server, callId, tab, root, since, before, unchanged, note]() {
        const std::shared_ptr<const CodeMap> now = CodeMap::shared(root);
        // A git commit's map is read from git (Blast::checkSince).
        Blast::Report report = !before ? Blast::checkSince(root, since, *now) : now == before ? Blast::Report() : Blast::check(*before, *now);
        report.note = note;
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, server, callId, tab, root, report, unchanged, note]() {
                if (!self || !server) {
                    return;
                }
                confirmThen(self->m_lsp.value(root), report, [self, server, callId, tab, unchanged, note](Blast::Report checked) {
                    if (!server) {
                        return;
                    }
                    // "Not a problem" is the project's, in any of its worktrees.
                    const int marked = leaveOutNotAProblem(checked, tab);
                    // What the agent saw here, it isn't told again at the turn's end.
                    if (self) {
                        for (const Blast::Finding &finding : std::as_const(checked.findings)) {
                            self->m_blastToldKeys.insert(finding.key());
                        }
                    }
                    QString text = checked.text();
                    if (text.isEmpty()) {
                        text = note.isEmpty() ? unchanged : note + u'\n' + unchanged;
                    }
                    // What it looked at, so an empty answer says whether a language was covered.
                    if (const QString looked = checked.checked(); !looked.isEmpty()) {
                        text += u'\n' + looked;
                    }
                    if (marked > 0) {
                        text += marked == 1 ? u"\n(1 the user marked as not a problem is left out.)"_s
                                            : u"\n(%1 the user marked as not a problem are left out.)"_s.arg(marked);
                    }
                    server->reply(callId, McpServer::textResult(text, !checked.error.isEmpty()));
                });
            },
            Qt::QueuedConnection);
    });
}

void AgentSession::blastNotAProblem(const QString &key, bool notAProblem)
{
    const QString root = projectFolder(m_workingDirectory);
    if (root.isEmpty() || key.isEmpty()) {
        return;
    }
    setNotAProblem(root, key, notAProblem);
    m_chat->markBlast(key, notAProblem);
    // The cards kept for devices that join later say so too.
    for (qsizetype i = 0; i < m_sessionLog.size(); ++i) {
        QJsonObject entry = m_sessionLog.at(i).toObject();
        if (entry.value(u"method").toString() != u"_plasmallm/blast"_s) {
            continue;
        }
        QJsonObject card = entry.value(u"params").toObject();
        QJsonArray findings = card.value(u"findings").toArray();
        bool changed = false;
        for (qsizetype f = 0; f < findings.size(); ++f) {
            QJsonObject finding = findings.at(f).toObject();
            if (finding.value(u"key").toString() == key && finding.value(u"notAProblem").toBool() != notAProblem) {
                finding.insert(u"notAProblem"_s, notAProblem);
                findings.replace(f, finding);
                changed = true;
            }
        }
        if (changed) {
            card.insert(u"findings"_s, findings);
            entry.insert(u"params"_s, card);
            m_sessionLog.replace(i, entry);
        }
    }
    Q_EMIT blastMarked(root, key, notAProblem);
    const QString what = QString(key).replace(u'\n', u" > "_s);
    appendLog(notAProblem ? u"blast_radius: the user marked %1 as not a problem"_s.arg(what)
                          : u"blast_radius: the user took back \"not a problem\" for %1"_s.arg(what));
}
