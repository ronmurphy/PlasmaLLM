#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>

// What uses a chat's tokens (TASKLIST item 65): each turn's real counts, as
// the agent gives them when the turn ends (Claude's adapter: new input, cache
// reads and writes, output, also by model), its cost, and how big each tool's
// results were, by tool, from what the agent forwards of them. One line a
// turn, for every project and chat, in <data>/plasmallm/tokens/<day>.jsonl,
// so days and ways of working can be compared (items 70, 71); context_check
// reads this chat's back.
class TokenLog
{
public:
    // A tool's results, added up by size: characters of text, and pictures
    // by their pixels (as Anthropic counts them).
    struct ToolUse {
        int calls = 0;
        qint64 chars = 0;
        int images = 0;
        qint64 imageTokens = 0;
        // About 4 characters a token: an estimate, which the turns' real
        // counts keep honest.
        qint64 tokens() const
        {
            return (chars + 3) / 4 + imageTokens;
        }
    };
    using Tools = QMap<QString, ToolUse>;

    static QString folder();

    // A turn begins, started by "person", "app", "note", "compaction" (the
    // app's /compact) or "remote" (the Claude app's Remote Control); `command`
    // is the agent's slash command it is, if any ("/remote-control"), without
    // its arguments.
    void turnStarted(const QString &by, const QString &command = {});
    // A tool_call or tool_call_update, as the agent sent it.
    void toolUpdate(const QJsonObject &update);
    // Records a compaction for agents that don't emit Claude's compact tool call.
    void recordCompaction(const QString &by, qint64 before, qint64 after, qint64 ms);
    // A chat was started (`fresh`) or reopened. The agent's running cost is
    // the chat's whole cost so far, which a reopened chat brings back, so its
    // first turn's own cost can't be told apart from what came before.
    void chatOpened(bool fresh);
    // The agent's running cost (usage_update's): the chat's total.
    void costReported(double amount);
    // The turn ended: writes its line. `result` is session/prompt's response
    // (empty for a turn from elsewhere, which has none).
    void turnEnded(const QString &project, const QString &chat, const QString &agent, const QString &stopReason, qint64 context,
                   const QJsonObject &result);

    // The tools of the turn under way: since its compaction, if it had one.
    const Tools &turnToolsSinceCompaction() const
    {
        return m_compactedInTurn ? m_toolsAfter : m_tools;
    }

    // This chat's lines, oldest first, from the last `days` days' files.
    static QList<QJsonObject> chatLines(const QString &chat, int days = 30);
    // What tools added to the chat since its last compaction (or since its
    // first measured turn), from its lines; whether a compaction was found.
    static Tools toolsSinceCompaction(const QList<QJsonObject> &lines, bool *compactionFound = nullptr);
    static void add(Tools &into, const Tools &from);
    static QJsonObject toJson(const Tools &tools);
    static Tools fromJson(const QJsonObject &json);
    // A picture's tokens, from its base64 data (0 if it can't be read).
    static qint64 imageTokens(const QByteArray &base64);

private:
    struct Call {
        QString name;
        bool subagent = false; // a subagent's: in its own context, not the chat's
        qint64 raw = -1; // rawOutput's text, once it came (what the model got)
        qint64 content = -1; // else the content's text (agents without rawOutput)
        qint64 terminal = 0; // a command's output, sent as terminal output
        int rawImages = 0, contentImages = 0;
        qint64 rawImageTokens = 0, contentImageTokens = 0;
        // As added to the turn so far.
        qint64 addedChars = 0;
        int addedImages = 0;
        qint64 addedImageTokens = 0;
    };
    void addToTurn(const Call &call, qint64 chars, int images, qint64 imageTokens, int calls);

    QString m_by;
    QString m_command;
    QElapsedTimer m_timer;
    QHash<QString, Call> m_calls;
    Tools m_tools; // this turn's
    Tools m_toolsAfter; // this turn's after a compaction in it
    Tools m_subagentTools; // this turn's subagents'
    bool m_compactedInTurn = false;
    QJsonObject m_compaction;
    double m_cost = -1; // the last running total reported, -1 while unknown
    double m_costAtStart = -1; // as the turn started
    // The app's /compact ended without a cost: the agent reports it with the
    // chat's next turn that costs something (claude-agent-acp 0.100).
    bool m_compactionUnpaid = false;
};
