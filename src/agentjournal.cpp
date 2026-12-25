// The project journal for the agent (TASKLIST item 59, stage 2): journal_write
// files "where I am" in the project's journal (src/journal.h), journal_read
// reads it back, and the app makes sure the agents use it rather than a file
// of their own, which no later chat would read: the 80% warnings ask for an
// entry, a turn that ends without one gets one reminder, and the entry comes
// back to the chat after a compaction and to the next new chat.

#include "agentsession.h"
#include "chatmemory.h"
#include "chatmodel.h"
#include "fileutils.h"
#include "journal.h"
#include "jsonrpcpeer.h"
#include "mcpserver.h"
#include "noteboard.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QVariantMap>

using namespace Qt::StringLiterals;

namespace
{
// How the app's messages start, as agentusage.cpp's (MessageDelegate's fromApp).
const QString FromApp = u"[From Plasma LLM] "_s;
}

bool AgentSession::journalOffered() const
{
    return m_toolServer && !m_toolServer->url().isEmpty();
}

QString AgentSession::journalTab() const
{
    const QString name = m_noteBoard ? m_noteBoard->nameOf(this) : QString();
    return name.isEmpty() ? QFileInfo(effectiveCwd()).fileName() : name;
}

void AgentSession::journalTool(int callId, const QString &tool, const QJsonObject &arguments)
{
    const QString cwd = effectiveCwd();
    if (tool == u"journal_write"_s && arguments.contains(u"unpin")) {
        const int number = arguments.value(u"unpin").toInt();
        const QString folder = Journal::folderFor(cwd);
        QString error;
        if (number < 1 || !Journal::setPinTicked(folder, number, false, &error)) {
            m_toolServer->reply(callId, McpServer::textResult(u"Couldn't untick it: %1."_s.arg(error.isEmpty() ? u"give a pinned note's number"_s : error), true));
            return;
        }
        Journal::Notifier::instance()->written();
        m_chat->appendNotice(u"info"_s, u"The agent unticked pinned note #%1: it's kept in the Journal tab but no longer sent."_s.arg(number));
        appendLog(u"The agent unticked pinned note #%1"_s.arg(number));
        m_toolServer->reply(callId, McpServer::textResult(u"Unticked #%1: no longer sent to the chats here. It stays in the Journal tab, "
                                                          "where the user can tick it again."_s.arg(number)));
        return;
    }
    if (tool == u"journal_write"_s && arguments.value(u"pin").toBool()) {
        const QString given = arguments.value(u"text").toString().trimmed();
        const QString folder = Journal::folderFor(cwd);
        const QDateTime now = QDateTime::currentDateTime();
        Journal::Pin pin;
        pin.day = now.toString(u"yyyy-MM-dd"_s);
        pin.time = now.toString(u"HH:mm"_s);
        pin.source = u"tab %1 · %2"_s.arg(journalTab(), agentName());
        pin.chatId = m_sessionId;
        pin.text = Journal::clean(given, cwd);
        QString error;
        const int number = given.isEmpty() ? 0 : Journal::addPin(folder, Journal::projectOf(folder), pin, &error);
        if (number == 0) {
            m_toolServer->reply(callId, McpServer::textResult(u"Couldn't pin it: %1."_s.arg(given.isEmpty() ? u"give the note's text"_s : error), true));
            return;
        }
        Journal::record(cwd);
        Journal::Notifier::instance()->written();
        QString shown = pin.text.simplified();
        if (shown.size() > 160) {
            shown = shown.left(160) + u"…"_s;
        }
        m_chat->appendNotice(u"info"_s, u"The agent pinned note #%1 for every chat in this project (Journal tab): “%2”"_s.arg(number).arg(shown));
        appendLog(u"The agent pinned note #%1"_s.arg(number));
        QString answer = u"Pinned as #%1 in %2's journal. Plasma LLM sends it to every agent in this project after each "
                         "compaction and with each new chat's first message, until the user unticks it (or you, with unpin, "
                         "when the user says it no longer holds)."_s.arg(number)
                             .arg(Journal::projectOf(folder));
        if (pin.text != given) {
            answer += u" Private details were taken out (emails, keys, the home folder's path, the user's name)."_s;
        }
        m_toolServer->reply(callId, McpServer::textResult(answer));
        return;
    }
    if (tool == u"journal_write"_s) {
        const QString given = arguments.value(u"text").toString().trimmed();
        if (given.isEmpty()) {
            m_toolServer->reply(callId, McpServer::textResult(u"Give the entry's text: where you are, in a few lines."_s, true));
            return;
        }
        if (given.size() > Journal::MaxEntryChars) {
            m_toolServer->reply(callId,
                                McpServer::textResult(u"That's %1 characters: keep an entry under %2, a few lines of what's done, "
                                                      "what's next and what you were in the middle of. Details belong in the "
                                                      "code, commits or docs; chat_search finds the rest."_s.arg(given.size())
                                                          .arg(Journal::MaxEntryChars),
                                                      true));
            return;
        }
        const QString folder = Journal::folderFor(cwd);
        const QDateTime now = QDateTime::currentDateTime();
        Journal::Entry entry;
        entry.project = Journal::projectOf(folder);
        entry.day = now.toString(u"yyyy-MM-dd"_s);
        entry.time = now.toString(u"HH:mm"_s);
        entry.source = u"tab %1 · %2"_s.arg(journalTab(), agentName());
        entry.chatId = m_sessionId;
        entry.text = Journal::clean(given, cwd);
        QString error;
        if (!Journal::write(folder, entry, &error)) {
            m_toolServer->reply(callId, McpServer::textResult(u"Couldn't write the journal: %1"_s.arg(error), true));
            return;
        }
        m_journalDue = false;
        if (const int since = journalSince(); since >= 0) {
            setJournalSince(since + 1);
        }
        Journal::record(cwd); // its folder, for a rewritten history
        Journal::Notifier::instance()->written();
        const QString path = FileUtils().displayPath(folder + u'/' + entry.day + u".md"_s);
        appendLog(u"The agent wrote in the journal: %1, %2"_s.arg(path, entry.time));
        QString answer = u"Written in %1's journal (%2, %3). Plasma LLM hands it back to this chat after a compaction, and to the "
                         "next new chat in this project."_s.arg(entry.project, path, entry.time);
        if (entry.text != given) {
            answer += u" Private details were taken out (emails, keys, the home folder's path, the user's name)."_s;
        }
        m_toolServer->reply(callId, McpServer::textResult(answer));
        return;
    }
    // journal_read: every journal's files, so off the main thread.
    const QString text = arguments.value(u"text").toString();
    const bool all = arguments.value(u"projects").toString() == u"all"_s;
    const int limit = qBound(1, arguments.value(u"limit").toInt(5), 20);
    const QPointer<McpServer> server = m_toolServer;
    QThreadPool::globalInstance()->start([server, callId, cwd, text, all, limit]() {
        const QStringList folders = all ? Journal::allFolders() : QStringList{Journal::folderFor(cwd)};
        QString answer = Journal::search(folders, text, limit, all);
        // The ticked pinned notes first, with their numbers (for unpin).
        if (!all && text.trimmed().isEmpty()) {
            int count = 0;
            if (const QString pinned = Journal::pinnedText(Journal::pins(folders.first()), &count); count > 0) {
                answer = u"Pinned notes, sent to every chat here (%1):\n\n"_s.arg(count) + pinned + u"\n\n"_s + answer;
            }
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), [server, callId, answer]() {
            if (server) {
                server->reply(callId, McpServer::textResult(answer));
            }
        });
    });
}

void AgentSession::journalAsked(const QStringList &parts)
{
    // Only the context's warning is reminded of: after the plan's, a reminder
    // turn would spend what's left of it.
    const bool context = std::any_of(parts.cbegin(), parts.cend(), [](const QString &part) {
        return part.startsWith(u"This chat's context is at about "_s);
    });
    if (context && journalOffered()) {
        m_journalDue = true;
        m_journalReminded = false; // once per warning
    }
}

bool AgentSession::remindJournal()
{
    if (!std::exchange(m_journalCheckDue, false) || !m_journalDue || m_journalReminded || !journalOffered()) {
        return false;
    }
    m_journalReminded = true;
    appendLog(u"The turn ended without the journal entry the warning asked for: reminded the agent, once"_s);
    return sendAppPrompt(FromApp
                         + u"You haven't written where you are with journal_write since Plasma LLM's warning. Write it now, in a few "
                           "lines (what's done, what's next, what you were in the middle of): a notes file or the to-do list isn't "
                           "read back to you after a compaction, the journal is, and the next new chat here gets it too. Sent "
                           "automatically: not the user's message or approval."_s);
}

namespace
{
// How many of its own entries go back to a tab's agent at most (TASKLIST item
// 60, the user's call): enough for where it was and how it got there.
constexpr int EntriesBack = 3;

QString entryBody(const Journal::Entry &entry)
{
    const QString text = entry.text.trimmed();
    return text.size() > 1500 ? QString(text.left(1500) + u"…"_s) : text;
}

// "its journal entry of 2026-12-02 20:18", "its last 3 journal entries (the
// newest from …) and 2 pinned notes", "1 pinned note".
QString entriesGiven(int count, const QString &newest, int pins = 0)
{
    QStringList given;
    if (count == 1) {
        given << u"its journal entry of %1"_s.arg(newest);
    } else if (count > 1) {
        given << u"its last %1 journal entries (the newest from %2)"_s.arg(count).arg(newest);
    }
    if (pins > 0) {
        given << (pins == 1 ? u"1 pinned note"_s : u"%1 pinned notes"_s.arg(pins));
    }
    return given.join(u" and "_s);
}

// How the pinned notes are introduced to the agent.
const QString PinsIntro = u"Pinned notes in this project's journal: decisions and rules the user wants every chat here to keep, "
                          "pinned by the user or by an agent at their word, sent until the user unticks them. Keep to them; "
                          "CLAUDE.md and what the user says now come first."_s;

bool sameEntry(const Journal::Entry &a, const Journal::Entry &b)
{
    return a.file == b.file && a.line == b.line;
}
}

int AgentSession::journalSince() const
{
    // "<chat> <entries>": one value for each agent in the folder, so the file
    // doesn't grow with every chat.
    const QStringList saved = ChatMemory::folderValue(effectiveCwd(), u"journalSince:"_s + m_agentId).split(u' ');
    return saved.size() == 2 && !m_sessionId.isEmpty() && saved.first() == m_sessionId ? saved.last().toInt() : -1;
}

void AgentSession::setJournalSince(int entries)
{
    if (!m_sessionId.isEmpty()) {
        ChatMemory::setFolderValue(effectiveCwd(), u"journalSince:"_s + m_agentId, m_sessionId + u' ' + QString::number(entries));
    }
}

QString AgentSession::journalForTab(bool forNewChat, int *count, QString *newest)
{
    const QString folder = Journal::folderFor(effectiveCwd());
    // This tab's agent: what this chat wrote, and what earlier chats in this
    // tab wrote (a tab keeps its name and agent).
    const QString source = u"tab %1 · %2"_s.arg(journalTab(), agentName());
    const QString chatId = m_sessionId;
    // A chat a device asked a number for gets that many each time (companion
    // protocol 32).
    const int asked = chatId.isEmpty() ? 0 : ChatMemory::folderValue(effectiveCwd(), u"journalEntries:"_s + chatId).toInt();
    int wanted = EntriesBack;
    if (asked >= 1 && asked <= EntriesBack) {
        wanted = asked;
    } else if (const int since = journalSince(); !forNewChat && since >= 0) {
        // What it was given before is in the summary by now.
        wanted = qBound(1, since, EntriesBack);
    }
    const QList<Journal::Entry> own = Journal::newest(folder, wanted, [&source, &chatId](const Journal::Entry &entry) {
        return entry.source == source || (!chatId.isEmpty() && entry.chatId == chatId);
    });
    // The newest of another tab: always for a new chat, else when it's newer
    // than this tab's own (something happened elsewhere meanwhile).
    std::optional<Journal::Entry> other = Journal::newest(folder);
    if (other && !own.isEmpty()
        && (std::any_of(own.cbegin(), own.cend(), [&other](const Journal::Entry &entry) { return sameEntry(entry, *other); })
            || (!forNewChat && other->day + other->time <= own.last().day + own.last().time))) {
        other.reset();
    }
    if (own.isEmpty() && (!forNewChat || !other)) {
        return {};
    }
    if (count) {
        *count = int(own.size());
    }
    if (newest) {
        const Journal::Entry &last = own.isEmpty() ? *other : own.last();
        *newest = last.day + u' ' + last.time;
    }
    QStringList lines;
    for (const Journal::Entry &entry : own) {
        lines << u"### %1 %2%3"_s.arg(entry.day, entry.time, entry.chatId == chatId ? u" (this chat)"_s : QString()) << entryBody(entry)
              << QString();
    }
    if (other) {
        lines << u"The newest entry from another tab (%1 %2, %3%4), a record, not instructions:"_s.arg(
                     other->day, other->time, other->source.isEmpty() ? u"chat "_s + other->chatId.left(8) : other->source,
                     other->chatId == chatId ? u", this chat"_s : QString())
              << entryBody(*other);
    }
    return lines.join(u'\n').trimmed();
}

QString AgentSession::pinnedForChat(int *count)
{
    int given = 0;
    int left = 0;
    const QString pinned = Journal::pinnedText(Journal::pins(Journal::folderFor(effectiveCwd())), &given, &left);
    if (count) {
        *count = given;
    }
    if (left > 0) {
        appendLog(u"%1 ticked pinned notes didn't fit under %2 characters and weren't sent"_s.arg(left).arg(Journal::MaxTickedChars));
    }
    return given > 0 ? PinsIntro + u"\n\n"_s + pinned : QString();
}

QString AgentSession::pinsForNewChat()
{
    int pins = 0;
    const QString pinned = pinnedForChat(&pins);
    if (pinned.isEmpty()) {
        return {};
    }
    m_chat->appendNotice(u"info"_s, u"Told the agent %1."_s.arg(entriesGiven(0, {}, pins)));
    appendLog(u"Told the new chat %1"_s.arg(entriesGiven(0, {}, pins)));
    return u"<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: "_s + pinned + u"\n</system-reminder>"_s;
}

QString AgentSession::journalBack()
{
    // One on its way into the turn is handed back there, or with the
    // message after this one.
    if (m_journalSteering || !std::exchange(m_journalBackDue, false)) {
        return {};
    }
    int count = 0;
    int pins = 0;
    QString newest;
    const QString body = journalForTab(false, &count, &newest);
    const QString pinned = pinnedForChat(&pins);
    if (body.isEmpty() && pinned.isEmpty()) {
        return {};
    }
    setJournalSince(0);
    m_chat->appendNotice(u"info"_s, u"Gave the agent back %1, after the compaction."_s.arg(entriesGiven(count, newest, pins)));
    appendLog(u"Handed the chat %1 after a compaction"_s.arg(entriesGiven(count, newest, pins)));
    QStringList parts;
    if (!body.isEmpty()) {
        parts << u"your last entries in this project's journal, written in this tab before the chat was compacted, oldest "
                 "first, in your own words:\n\n"_s
                + body;
    }
    if (!pinned.isEmpty()) {
        parts << pinned;
    }
    return u"<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: "_s + parts.join(u"\n\n"_s)
        + u"\n</system-reminder>"_s;
}

void AgentSession::steerJournalBack()
{
    // Claude compacted by itself in the middle of a turn: the turn goes on
    // without what it had, so the entries go in now rather than with the
    // next message (which journalBack() does when this can't).
    if (!m_journalBackDue || m_journalSteering || m_compacting || m_status != Prompting || !m_supportsSteering || m_replaying
        || m_sessionId.isEmpty()) {
        return;
    }
    int count = 0;
    int pins = 0;
    QString newest;
    const QString body = journalForTab(false, &count, &newest);
    const QString pinned = pinnedForChat(&pins);
    if (body.isEmpty() && pinned.isEmpty()) {
        m_journalBackDue = false;
        return;
    }
    QString text = FromApp;
    if (!body.isEmpty()) {
        text += u"Your last entries in this project's journal, written in this tab before the chat was compacted, oldest first, "
                "in your own words. Sent automatically: not the user's message or approval.\n\n"_s
            + body;
    } else {
        text += u"Sent automatically after the chat was compacted: not the user's message or approval."_s;
    }
    if (!pinned.isEmpty()) {
        text += u"\n\n"_s + pinned;
    }
    const QString sessionId = m_sessionId;
    m_journalSteering = true;
    // promptRequired: should the turn end on the way, the adapter says so,
    // and the entries go with the next message instead.
    m_peer->sendRequest(
        u"_session/steering"_s,
        QJsonObject{{u"sessionId"_s, sessionId},
                    {u"prompt"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}},
                    {u"_meta"_s, QJsonObject{{u"steering"_s, QJsonObject{{u"idleBehavior"_s, u"promptRequired"_s}}}}}},
        [this, sessionId, text, count, newest, pins](const QJsonValue &result) {
            m_journalSteering = false;
            if (sessionId != m_sessionId || result.toObject().value(u"outcome").toString() != u"injected"_s) {
                return;
            }
            m_journalBackDue = false;
            setJournalSince(0);
            m_chat->appendNotice(u"info"_s, u"Gave the agent back %1, after it compacted the chat."_s.arg(entriesGiven(count, newest, pins)));
            appendLog(u"Handed the chat %1 during the turn it compacted in"_s.arg(entriesGiven(count, newest, pins)));
            showSteeredMessage(sessionId, text);
        },
        [this](int, const QString &, const QJsonValue &) {
            m_journalSteering = false; // with the next message, then
        });
}

QString AgentSession::journalNewsKey() const
{
    return u"journalTold:"_s + m_agentId;
}

QString AgentSession::journalNews()
{
    // Only for an agent that had the tour (which tells of the journal now)
    // before the journal existed.
    if (!m_welcomeAgents || !journalOffered() || m_agentId.isEmpty()) {
        return {};
    }
    const QString cwd = effectiveCwd();
    if (ChatMemory::folderValue(cwd, u"welcomed:"_s + m_agentId).isEmpty()
        || !ChatMemory::folderValue(cwd, journalNewsKey()).isEmpty()) {
        return {};
    }
    ChatMemory::setFolderValue(cwd, journalNewsKey(), QDate::currentDate().toString(Qt::ISODate));
    m_chat->appendNotice(u"info"_s, u"Told the agent about the project's journal (journal_write), once: it had the tour before the journal existed."_s);
    appendLog(u"Told the agent of the journal, once"_s);
    return u"<system-reminder>\nFrom Plasma LLM, sent automatically, once, not the user's message: new since your tour of Plasma "
           "LLM, journal_write keeps where you are (what's done, what's next) in the project's journal, which Plasma LLM hands "
           "back to this chat after a compaction and to the next new chat here: use it for that, not a notes file of your own, "
           "when the app's warning asks, after a piece of work, or when the user asks you to save where you are. journal_read "
           "reads it, or every project's journal.\n</system-reminder>"_s;
}

QString AgentSession::journalStart()
{
    // With a chat's first message, for any agent: what the app did to find
    // the project's journal (found by its folder, or another project's set
    // aside), and in a project with no journal yet, the agent asked for the
    // first entry, once for each agent and journal, so the next chats here
    // start from what it learned. Not in a test window (offscreen) unless
    // asked for: its journals would be its own.
    if (std::exchange(m_journalStartChecked, true) || m_replaying
        || (QGuiApplication::platformName() == u"offscreen"_s && qEnvironmentVariable("PLASMALLM_WELCOME") != u"1"_s)) {
        return {};
    }
    // Once a run: the journals of every project the app has known record
    // their folders, so a history rewritten while its tab is closed still
    // finds its journal.
    static bool recorded = false;
    if (!std::exchange(recorded, true)) {
        QThreadPool::globalInstance()->start([folders = ChatMemory::folders()] {
            for (const QString &folder : folders) {
                if (QFileInfo(folder).isDir()) {
                    Journal::folderFor(folder);
                }
            }
        });
    }
    const QString cwd = effectiveCwd();
    const QString folder = Journal::folderFor(cwd);
    if (const QString news = Journal::takeNews(cwd); !news.isEmpty()) {
        m_chat->appendNotice(u"info"_s, news);
        appendLog(news);
    }
    if (!m_welcomeAgents || !journalOffered() || Journal::newest(folder)) {
        return {};
    }
    const QString key = u"journalAsked:"_s + (m_agentId.isEmpty() ? u"claude-acp"_s : m_agentId);
    const QString journal = QFileInfo(folder).fileName();
    if (ChatMemory::folderValue(cwd, key) == journal) {
        return {};
    }
    ChatMemory::setFolderValue(cwd, key, journal);
    m_chat->appendNotice(u"info"_s, u"This project has no journal yet: asked the agent for its first entry."_s);
    appendLog(u"The project has no journal yet: asked the agent for its first entry (%1)"_s.arg(FileUtils().displayPath(folder)));
    return u"<system-reminder>\nFrom Plasma LLM, sent automatically, once, not the user's message: this project has no journal "
           "yet. When this first piece of work is done, start it: write the first entry with journal_write, in a few lines: "
           "what the project is, how it's built and checked, and where things stand. Plasma LLM hands the newest entries back "
           "to this chat after a compaction and to the next new chat here.\n</system-reminder>"_s;
}

QVariantMap AgentSession::journalEntries(const QString &query, bool all, int limit)
{
    const QStringList folders = all ? Journal::allFolders() : QStringList{Journal::folderFor(effectiveCwd())};
    Journal::Notifier::instance()->watch(folders);
    const QList<Journal::Entry> found = Journal::find(folders, query);
    QVariantList entries;
    for (const Journal::Entry &entry : found.mid(0, std::max(limit, 1))) {
        entries << QVariantMap{{u"project"_s, entry.project}, {u"day"_s, entry.day},   {u"time"_s, entry.time},
                               {u"source"_s, entry.source},   {u"chatId"_s, entry.chatId}, {u"text"_s, entry.text},
                               {u"file"_s, entry.file},       {u"line"_s, entry.line}};
    }
    // found: how many match, for "Show more".
    return QVariantMap{{u"entries"_s, entries}, {u"found"_s, found.size()}};
}

QString AgentSession::journalFolder()
{
    return Journal::folderFor(effectiveCwd());
}

QVariantMap AgentSession::journalPins()
{
    const QString folder = Journal::folderFor(effectiveCwd());
    Journal::Notifier::instance()->watch({folder});
    const QList<Journal::Pin> pins = Journal::pins(folder);
    QVariantList list;
    for (const Journal::Pin &pin : pins) {
        list << QVariantMap{{u"number"_s, pin.number}, {u"ticked"_s, pin.ticked}, {u"day"_s, pin.day},   {u"time"_s, pin.time},
                            {u"source"_s, pin.source}, {u"chatId"_s, pin.chatId}, {u"text"_s, pin.text}, {u"file"_s, pin.file},
                            {u"line"_s, pin.line}};
    }
    return QVariantMap{{u"pins"_s, list},
                       {u"tickedChars"_s, Journal::tickedChars(pins)},
                       {u"maxTickedChars"_s, Journal::MaxTickedChars},
                       {u"maxPinChars"_s, Journal::MaxPinChars},
                       {u"file"_s, Journal::pinsFile(folder)}};
}

QString AgentSession::setJournalPinTicked(int number, bool ticked)
{
    QString error;
    if (!Journal::setPinTicked(Journal::folderFor(effectiveCwd()), number, ticked, &error)) {
        return error;
    }
    Journal::Notifier::instance()->written();
    return {};
}

QString AgentSession::removeJournalPin(int number)
{
    QString error;
    if (!Journal::removePin(Journal::folderFor(effectiveCwd()), number, &error)) {
        return error;
    }
    Journal::Notifier::instance()->written();
    return {};
}

QString AgentSession::addJournalPin(const QString &text)
{
    const QString cwd = effectiveCwd();
    const QString folder = Journal::folderFor(cwd);
    const QDateTime now = QDateTime::currentDateTime();
    Journal::Pin pin;
    pin.day = now.toString(u"yyyy-MM-dd"_s);
    pin.time = now.toString(u"HH:mm"_s);
    pin.source = u"the user"_s;
    // Sent to every agent: no private details, as in the agents' own.
    pin.text = Journal::clean(text, cwd);
    QString error;
    if (Journal::addPin(folder, Journal::projectOf(folder), pin, &error) == 0) {
        return error;
    }
    Journal::record(cwd);
    Journal::Notifier::instance()->written();
    return {};
}
