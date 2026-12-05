#pragma once

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

// What the app remembers about chats, per project folder: the last chat it
// had open there (to reopen it) and the chats the user bookmarked.
//
// Kept in one small JSON file under the user's data folder
// (~/.local/share/plasmallm/chats.json on Linux), shared by all the window's
// tabs. Every change re-reads the file first, so two
// instances running at once do not undo each other's edits.
class ChatMemory
{
public:
    // Each agent's own last chat in the folder (agent: an AgentCatalog id;
    // empty or "claude-acp" for Claude's, kept as before).
    static QString lastChat(const QString &folder, const QString &agent = {});
    static void setLastChat(const QString &folder, const QString &sessionId, const QString &agent = {});
    // Forgets `sessionId` as the folder's last chat (e.g. it no longer exists).
    static void forgetLastChat(const QString &folder, const QString &sessionId, const QString &agent = {});

    static QStringList bookmarks(const QString &folder);
    // Every folder something is kept for: the projects the app has known.
    static QStringList folders();

    // A per-folder choice, e.g. "agentTerminal"; empty when none. Setting an
    // empty value forgets it.
    static QString folderValue(const QString &folder, const QString &name);
    static void setFolderValue(const QString &folder, const QString &name, const QString &value);
    static void setBookmarked(const QString &folder, const QString &sessionId, bool bookmarked);

    // The options the user picked for an agent in the folder (model, effort…),
    // by config option id: Claude's adapter keeps a pick only for its chat, so
    // the app sets them again on each new or reopened chat.
    static QJsonObject agentOptions(const QString &folder, const QString &agent);
    static void setAgentOption(const QString &folder, const QString &agent, const QString &configId, const QJsonValue &value);

    static QString filePath();

    // The messages of a chat that were typed elsewhere (the Claude app over
    // Remote Control), by the agent's message id, so a reopened chat still
    // marks them.
    static QSet<QString> remoteMessages(const QString &sessionId);
    static void addRemoteMessage(const QString &sessionId, const QString &messageId);
    // The messages the user sent while the agent worked, which went into its
    // turn, by steeredKey: the agent's history doesn't say, and the adapter
    // gives them no id of ours.
    static QSet<QString> steeredMessages(const QString &sessionId);
    static void addSteeredMessage(const QString &sessionId, const QString &key);
    static QString steeredKey(const QString &text);

private:
    static QJsonObject load();
    static QSet<QString> idsOf(const QString &field, const QString &sessionId);
    static void addId(const QString &field, const QString &sessionId, const QString &id);
    static void save(const QJsonObject &root);
    static QString key(const QString &folder);
};
