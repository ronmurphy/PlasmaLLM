#include "agentkeys.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
QJsonArray readKeys()
{
    QFile file(AgentKeys::filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object().value(u"keys").toArray();
}

void writeKeys(const QJsonArray &keys)
{
    const QString path = AgentKeys::filePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject{{u"keys"_s, keys}}).toJson(QJsonDocument::Indented));
        file.commit();
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner); // secrets: the user's only
}

bool validName(const QString &name)
{
    static const QRegularExpression variable(u"^[A-Za-z_][A-Za-z0-9_]*$"_s);
    return variable.match(name).hasMatch();
}
}

AgentKeys::AgentKeys(QObject *parent)
    : QObject(parent)
{
    connect(notifier(), &AgentKeys::changed, this, &AgentKeys::changed);
}

AgentKeys::AgentKeys(NotifierTag)
    : QObject(nullptr)
{
}

AgentKeys *AgentKeys::notifier()
{
    // Made with the tag, so it doesn't connect to itself.
    static AgentKeys *instance = new AgentKeys(NotifierTag{});
    return instance;
}

QString AgentKeys::filePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/plasmallm/keys.json"_s;
}

QHash<QString, QString> AgentKeys::forAgent(const QString &agentId)
{
    QHash<QString, QString> out;
    const QJsonArray keys = readKeys();
    // Those for every agent first, so the agent's own win.
    for (const QString &agent : {u"all"_s, agentId}) {
        for (const QJsonValue &entry : keys) {
            const QJsonObject key = entry.toObject();
            if (key.value(u"agent").toString() == agent && validName(key.value(u"name").toString())) {
                out.insert(key.value(u"name").toString(), key.value(u"value").toString());
            }
        }
    }
    return out;
}

QVariantList AgentKeys::keys() const
{
    QVariantList out;
    for (const QJsonValue &entry : readKeys()) {
        const QJsonObject key = entry.toObject();
        out.append(QVariantMap{{u"agent"_s, key.value(u"agent").toString()}, {u"name"_s, key.value(u"name").toString()}});
    }
    std::sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        const QVariantMap ma = a.toMap(), mb = b.toMap();
        if (ma.value(u"agent"_s) != mb.value(u"agent"_s)) {
            // "all" first, then the agents by id.
            if (ma.value(u"agent"_s) == u"all"_s || mb.value(u"agent"_s) == u"all"_s) {
                return ma.value(u"agent"_s) == u"all"_s;
            }
            return ma.value(u"agent"_s).toString() < mb.value(u"agent"_s).toString();
        }
        return ma.value(u"name"_s).toString() < mb.value(u"name"_s).toString();
    });
    return out;
}

bool AgentKeys::set(const QString &agent, const QString &name, const QString &value)
{
    if (agent.isEmpty() || !validName(name) || value.isEmpty()) {
        return false;
    }
    QJsonArray keys;
    for (const QJsonValue &entry : readKeys()) {
        const QJsonObject key = entry.toObject();
        if (key.value(u"agent").toString() != agent || key.value(u"name").toString() != name) {
            keys.append(key);
        }
    }
    keys.append(QJsonObject{{u"agent"_s, agent}, {u"name"_s, name}, {u"value"_s, value}});
    writeKeys(keys);
    Q_EMIT notifier()->changed();
    return true;
}

void AgentKeys::remove(const QString &agent, const QString &name)
{
    QJsonArray keys;
    for (const QJsonValue &entry : readKeys()) {
        const QJsonObject key = entry.toObject();
        if (key.value(u"agent").toString() != agent || key.value(u"name").toString() != name) {
            keys.append(key);
        }
    }
    writeKeys(keys);
    Q_EMIT notifier()->changed();
}
