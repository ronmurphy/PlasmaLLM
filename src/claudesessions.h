#pragma once

#include <QString>

// Claude Code's own conversation store, read for details ACP's session/list
// does not carry.
//
// The `claude` CLI (and claude-agent-acp, which runs it) keeps every
// conversation as a JSON-lines transcript under
// `~/.claude/projects/<cwd, every non-alphanumeric character turned into "-">/<session id>.jsonl`.
// Listing and resuming sessions is the agent's job (session/list, session/load);
// this only adds what helps tell sessions apart in the History list: the last
// thing the user typed, and whether the session was written to moments ago
// (probably still open in a terminal).
//
// Ported from Kognit (crates/kognit-app/src/claude_sessions.rs).
namespace ClaudeSessions
{
struct TranscriptInfo {
    bool exists = false;
    qint64 modifiedMs = 0; // last write, ms since the epoch
    QString lastPrompt; // the newest prompt the user actually typed, one line
};

// "/home/me/Project" -> "-home-me-Project"
QString encodeCwd(const QString &cwd);
// ~/.claude/projects/<encoded cwd>, whether or not it exists.
QString projectDir(const QString &cwd);
// Reads the end of the session's transcript (at most `tailBytes`).
TranscriptInfo transcriptInfo(const QString &cwd, const QString &sessionId, qint64 tailBytes = 1 << 20);
// What the user typed in a prompt, or an empty string for user turns they did
// not write (slash-command echoes, task notices, compaction summaries).
QString typedText(const QString &text);
}
