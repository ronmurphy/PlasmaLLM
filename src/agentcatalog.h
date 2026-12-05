#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class QNetworkReply;

// The ACP agents a tab can run (TASKLIST item 8): Claude, the default, the
// agents in the ACP Registry (agentclientprotocol.com), and the user's own
// in ~/.config/plasmallm/agents.json. One agent per tab, always.
//
// The registry comes built in (src/agents/registry.json), so the list works
// offline; a fresher copy is fetched at most once a day and cached.
// PLASMALLM_AGENT_REGISTRY names a file to use instead, with no fetch (tests).
//
// Whether an agent can start is checked each time the list is read (at
// start-up, and each time a menu of agents opens), so installing what one
// needs makes it ready without a restart. An agent the registry has only as
// a download, which Plasma LLM can't install yet, runs from its own program
// when the user has installed that (e.g. Antigravity's `agy acp`).
class AgentCatalog : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    // The agents for menus, featured first: maps with id, name, description,
    // kind, ready, why, tested, featured, isDefault.
    Q_PROPERTY(QVariantList agents READ agents NOTIFY agentsChanged)
    // The command line of the default agent (the setting "agentCommand").
    Q_PROPERTY(QString defaultCommand READ defaultCommand WRITE setDefaultCommand NOTIFY defaultCommandChanged)

public:
    // Claude through claude-agent-acp, whatever the registry says about it.
    static QString defaultId();

    explicit AgentCatalog(QObject *parent = nullptr);
    ~AgentCatalog() override;

    QVariantList agents() const;
    // The same for devices (companion protocol 15).
    QJsonArray agentsJson() const;
    QString defaultCommand() const
    {
        return m_defaultCommand;
    }
    void setDefaultCommand(const QString &command);

    Q_INVOKABLE bool has(const QString &id) const;
    Q_INVOKABLE QString name(const QString &id) const;
    // The command line that starts it (empty for an unknown id).
    Q_INVOKABLE QString command(const QString &id) const;
    // Why it can't start now, in a sentence; empty when it can.
    Q_INVOKABLE QString problem(const QString &id) const;
    // Reads the files again and, if due (or forced), fetches the registry.
    Q_INVOKABLE void refresh(bool force = false);

Q_SIGNALS:
    void agentsChanged();
    void defaultCommandChanged();

private:
    struct Agent {
        QString id;
        QString name;
        QString version;
        QString description;
        QString website;
        QString icon;
        // "default", "npx", "uvx", "binary" or "command" (the user's own).
        QString kind;
        QString package; // npx, uvx
        QStringList args;
        QString commandLine; // "command"
        // "binary": the download's program for this computer, by its file
        // name, which runs with `args` when installed on the PATH.
        QString program;
        bool local = false;
    };

    void load();
    void readRegistry(const QByteArray &json);
    void readLocal(const QString &path);
    const Agent *find(const QString &id) const;
    bool ready(const Agent &agent, QString *why) const;
    // A "binary" agent's command line from what's installed; empty if nothing is.
    QString installedCommand(const Agent &agent) const;
    QString commandOf(const Agent &agent) const;
    int rank(const Agent &agent) const;
    QJsonObject json(const Agent &agent) const;
    void fetched(QNetworkReply *reply);
    static QString cachePath();

    QList<Agent> m_agents;
    QString m_defaultCommand = QStringLiteral("claude-agent-acp");
    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
};
