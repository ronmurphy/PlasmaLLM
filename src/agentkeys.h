#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

// API keys and other secrets for the agents, each for one agent (its
// AgentCatalog id) or for every agent ("all"), given to the agent as an
// environment variable when it starts. Unlike the "Environment" setting,
// which every agent gets and which sits in the settings file, these are kept
// apart in ~/.config/plasmallm/keys.json, readable only by the user, and a
// value never comes back out: Settings lists the names, not the values.
class AgentKeys : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // [{agent, name}] for Settings, by agent then name. No values.
    Q_PROPERTY(QVariantList keys READ keys NOTIFY changed)

public:
    explicit AgentKeys(QObject *parent = nullptr);

    static QString filePath();
    // The variables for an agent about to start: its own, over those for all.
    static QHash<QString, QString> forAgent(const QString &agentId);

    QVariantList keys() const;
    Q_INVOKABLE QString path() const
    {
        return filePath();
    }
    // Saves a value (replacing the agent's key of that name). The name must be
    // a variable name: letters, digits and underscores, not starting with a
    // digit. Returns false, saving nothing, for a bad name or an empty value.
    Q_INVOKABLE bool set(const QString &agent, const QString &name, const QString &value);
    Q_INVOKABLE void remove(const QString &agent, const QString &name);

Q_SIGNALS:
    void changed();

private:
    struct NotifierTag {
    };
    explicit AgentKeys(NotifierTag);
    // One object for the whole app, which emits changed() after any change,
    // so every Settings page and session hears of it.
    static AgentKeys *notifier();
};
