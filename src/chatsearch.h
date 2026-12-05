#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>

// The agent's chat_search tool (TASKLIST item 33): the user's exact words, a
// decision or a number from anywhere in the chat, also from before a
// compaction summarised it away, with a small search instead of reading the
// whole transcript.
namespace ChatSearch
{
struct Message {
    bool fromUser = false;
    QString text;
    QString when; // "2026-11-28 15:23", when known
};

// Claude Code's transcript of the chat (all of it, across compactions),
// oldest first; empty when there is none (another agent).
QList<Message> claudeTranscript(const QString &cwd, const QString &sessionId);
// What Plasma LLM recorded of the chat (session/update params), oldest first.
QList<Message> fromLog(const QJsonArray &log);
// The tool's answer: the messages with every word of `query` (any case),
// newest first, at most `limit`, each as a short excerpt. `who` is "user",
// "agent" or empty for both.
QString search(const QList<Message> &messages, const QString &query, const QString &who, int limit);

// The shared memory's first stage (TASKLIST item 59): a project's past chats.
// `folders` are the project's worktrees; their Claude transcripts are read
// (other agents keep none). Slow for big projects (gigabytes): run these off
// the main thread.

// chat_search over every chat of the project, newest message first, as short
// excerpts, each with a ref ("be6d298c:9f3a2b1c") that fullMessage() opens.
// `current` is this chat's id, and `asked` the start of the running turn's
// prompt, left out.
QString searchProject(const QStringList &folders, const QString &current, const QString &asked, const QString &query,
                      const QString &who, int limit);
// One whole message, by a ref searchProject() gave.
QString fullMessage(const QStringList &folders, const QString &ref);

// How the newest chat in `folder` ended, leaving out the chats in `skip`
// (this one, and those open in other tabs, which are still going on): its
// last `count` messages, read from the end of its transcript.
struct LastChat {
    QString id;
    QString when; // its last write, "2026-12-02 17:30"
    QList<Message> messages; // oldest first
};
LastChat lastChat(const QString &folder, const QStringList &skip, int count);
}
