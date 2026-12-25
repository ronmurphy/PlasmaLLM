// The reminder to look at several things at once (TASKLIST item 75).
//
// Every step of an agent (one request to the model) reads the whole chat
// again, so a step that only reads one file or runs one search costs mostly
// that. Measured over 14 days (2026-12-24, token-costs.py): steps that only
// looked, right after another such one, were 15.7% of the chats' cost, though
// the agents are told to combine calls when they start. So the app says it
// when it happens: after a few such steps in a row in a chat already big, in
// the running turn, as the usage warning (Claude's steering).
//
// Steps are told apart by the adapter's usage_updates: one with new numbers
// comes when a request starts and one when it ends, and its calls between.

#include "agentsession.h"
#include "jsonrpcpeer.h"
#include "searchanswers.h"

#include <QJsonArray>

using namespace Qt::StringLiterals;

namespace
{

constexpr int StepsInARow = 3;
constexpr int MaxRemindersPerTurn = 3;
// Below this, reading the chat again costs little.
constexpr qint64 SmallChat = 80000;
// A command with this many reads and searches already combines them.
constexpr int Combined = 3;

// How many things a call reads or searches; 0 if it does anything else.
int looksOf(const QString &tool, const QJsonObject &input)
{
    static const QSet<QString> lookers{u"Read"_s,
                                       u"Grep"_s,
                                       u"Glob"_s,
                                       u"mcp__plasmallm__code_map"_s,
                                       u"mcp__plasmallm__go_to_definition"_s,
                                       u"mcp__plasmallm__find_references"_s,
                                       u"mcp__plasmallm__find_implementations"_s};
    if (lookers.contains(tool)) {
        return 1;
    }
    return tool == u"Bash"_s ? SearchAnswers::looksIn(input.value(u"command").toString()) : 0;
}

} // namespace

void AgentSession::lookToolUpdate(const QString &toolCallId, const QJsonObject &update)
{
    const QJsonObject claude = update.value(u"_meta").toObject().value(u"claudeCode").toObject();
    // A subagent's calls are steps of its own chat, which can't be told.
    if (!claude.value(u"parentToolUseId").toString().isEmpty()) {
        return;
    }
    if (update.value(u"sessionUpdate").toString() == u"tool_call"_s) {
        m_stepLooks.insert(toolCallId, 0);
    }
    // The input comes with the call, or with updates before its step ends.
    if (const auto call = m_stepLooks.find(toolCallId); call != m_stepLooks.end() && update.value(u"rawInput").isObject()) {
        *call = looksOf(claude.value(u"toolName").toString(), update.value(u"rawInput").toObject());
    }
}

void AgentSession::lookStepEnded()
{
    if (m_stepLooks.isEmpty()) {
        return; // a step starting, or one of words only
    }
    const int looks = m_stepLooks.size() == 1 ? *m_stepLooks.cbegin() : 0;
    m_stepLooks.clear();
    m_looksInARow = looks > 0 && looks < Combined ? m_looksInARow + 1 : 0;
    if (!m_remindLooks || m_looksInARow < StepsInARow || m_contextUsed < SmallChat || m_lookReminders >= MaxRemindersPerTurn || !m_supportsSteering
        || m_status != Prompting || m_sessionId.isEmpty() || m_replaying) {
        return;
    }
    m_looksInARow = 0;
    ++m_lookReminders;
    // A token read again costs a tenth of a new one's price; one of a result
    // about 4 in all, with the steps after it that read it too (measured).
    // The chat folds the message by how it starts (MessageDelegate.qml's
    // looksTold): change them together, and docs/companion-protocol.md.
    const QString text = u"[From Plasma LLM] Your last %1 steps each looked at one thing. Every step reads this whole chat again, about "
                         "%2k tokens, which costs about as much as %3k tokens of results. When you already know what to look at "
                         "next, ask for it together: several calls in one step, or one command with the reads and searches joined "
                         "by `;`. Reading a larger part of a file once is cheaper than coming back for the rest. When what to look "
                         "at next depends on what you find, one at a time is right. Tell subagents you start the same. Carry on "
                         "with what you were doing.\nSent automatically: not the user's message or approval."_s
                             .arg(QString::number(StepsInARow), QString::number(m_contextUsed / 1000),
                                  QString::number(std::max<qint64>(1, qRound64(double(m_contextUsed) / 40000))));
    const QString sessionId = m_sessionId;
    // promptRequired: should the turn end on the way, the adapter says so,
    // and the reminder is dropped: by then it's late.
    m_peer->sendRequest(
        u"_session/steering"_s,
        QJsonObject{{u"sessionId"_s, sessionId},
                    {u"prompt"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}},
                    {u"_meta"_s, QJsonObject{{u"steering"_s, QJsonObject{{u"idleBehavior"_s, u"promptRequired"_s}}}}}},
        [this, sessionId, text](const QJsonValue &result) {
            if (sessionId == m_sessionId && result.toObject().value(u"outcome").toString() == u"injected"_s) {
                showSteeredMessage(sessionId, text);
                appendLog(u"Reminded the agent to look at several things at once"_s);
            }
        },
        [](int, const QString &, const QJsonValue &) {});
}

void AgentSession::resetLooks()
{
    m_stepLooks.clear();
    m_looksInARow = 0;
    m_lookReminders = 0;
}
