#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

// Persistent "Always allow" rules for agents whose permission requests have no
// allow_always option of their own (Antigravity offers only Allow and Deny).
//
// Two scopes, kept in ~/.local/share/plasmallm/allow-rules.json:
// - chat rules, keyed by session id (dropped after 30 days without use);
// - project rules, keyed by project folder (AgentSession::projectFolder) and
//   agent catalog id, shared by every chat of that agent in that project.
class AllowRules : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // [{folder, agent, key, label}] across every project, for Settings > Agents.
    Q_PROPERTY(QVariantList projectRules READ projectRules NOTIFY changed)

public:
    explicit AllowRules(QObject *parent = nullptr);

    static QString filePath();

    static bool isChatAllowed(const QString &sessionId, const QString &key);
    static bool isProjectAllowed(const QString &folder, const QString &agentId, const QString &key);
    static void addChatRule(const QString &sessionId, const QString &key, const QString &label);
    static void addProjectRule(const QString &folder, const QString &agentId, const QString &key, const QString &label);
    static void removeChatRule(const QString &sessionId, const QString &key);
    static void removeProjectRule(const QString &folder, const QString &agentId, const QString &key);
    // Every key of a chat's rules (none once unused for too long), and of a
    // project's, for rules that are matched together (a command's starts).
    static QStringList chatKeys(const QString &sessionId);
    static QStringList projectKeys(const QString &folder, const QString &agentId);
    // A chat's rule was used today: keeps its rules from being dropped.
    static void markChatUsed(const QString &sessionId);

    QVariantList projectRules() const;
    Q_INVOKABLE QVariantList rulesForChat(const QString &sessionId) const;
    Q_INVOKABLE QVariantList rulesForProject(const QString &folder, const QString &agentId) const;
    Q_INVOKABLE int countFor(const QString &sessionId, const QString &folder, const QString &agentId) const;
    Q_INVOKABLE void removeChat(const QString &sessionId, const QString &key);
    Q_INVOKABLE void removeProject(const QString &folder, const QString &agentId, const QString &key);
    Q_INVOKABLE QString path() const
    {
        return filePath();
    }

Q_SIGNALS:
    void changed();

private:
    struct NotifierTag {
    };
    explicit AllowRules(NotifierTag);
    static AllowRules *notifier();
};
