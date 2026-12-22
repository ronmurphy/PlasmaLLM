#pragma once

#include <QJsonArray>
#include <QString>

// A chat's history from Claude Code's own transcript, as the session updates
// Claude's adapter replays, from the last compaction on (TASKLIST item 73).
// Adapters from 0.115 on replay everything, from before every compaction
// too, when a chat is opened, which took minutes for a long chat; opened
// with session/resume instead, which replays nothing, the chat shows this.
namespace ClaudeHistory
{
struct Replay {
    QJsonArray updates; // ACP `update` objects, oldest first
    bool found = false; // the transcript was there
    bool compacted = false; // what came before the last compaction is left out
    bool trimmed = false; // a long chat never compacted: its oldest messages are left out
};
Replay afterLastCompaction(const QString &cwd, const QString &sessionId);
}
