#include "allowrules.h"

#include <QDate>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr int ChatRuleKeepDays = 30;

QString cleanFolder(const QString &folder)
{
    return folder.isEmpty() ? QString() : QDir::cleanPath(folder);
}

QString todayIso()
{
    return QDate::currentDate().toString(Qt::ISODate);
}

bool isExpiredChat(const QJsonObject &chat)
{
    const QDate used = QDate::fromString(chat.value(u"usedAt").toString(), Qt::ISODate);
    return used.isValid() && used < QDate::currentDate().addDays(-ChatRuleKeepDays);
}

QString fallbackLabel(const QString &key)
{
    if (key.startsWith(u"command|"_s)) {
        const qsizetype second = key.indexOf(u'|', 8);
        return second >= 0 ? key.mid(second + 1) : key.mid(8);
    }
    if (key.startsWith(u"start|"_s)) {
        const qsizetype second = key.indexOf(u'|', 6);
        return (second >= 0 ? key.mid(second + 1) : key.mid(6)) + u" …"_s;
    }
    if (key.startsWith(u"tool|"_s)) {
        return key.mid(5);
    }
    return key;
}

// What the file would hold if the last save had worked. When the folder can't
// be written (read-only, full disk) the rules still hold for the rest of the
// run, as they did before they were saved to disk; the next save that works
// writes them. `path` is the file it stands in for.
struct Unsaved {
    QString path;
    QJsonObject root;
    bool pending = false;
};
Unsaved &unsaved()
{
    static Unsaved instance;
    return instance;
}

QJsonObject loadRoot()
{
    const QString path = AllowRules::filePath();
    if (const Unsaved &held = unsaved(); held.pending && held.path == path) {
        return held.root;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray bytes = file.readAll();
    file.close();
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        // Keep the unreadable file aside rather than silently overwriting it.
        const QString badPath = path + u".bad"_s;
        QFile::remove(badPath);
        if (QFile::rename(path, badPath)) {
            qWarning().noquote() << u"allow-rules.json could not be read (%1); moved to %2"_s.arg(
                error.error != QJsonParseError::NoError ? error.errorString() : u"expected a JSON object"_s, badPath);
        } else {
            qWarning().noquote() << u"allow-rules.json could not be read (%1); could not move to %2"_s.arg(
                error.error != QJsonParseError::NoError ? error.errorString() : u"expected a JSON object"_s, badPath);
        }
        return {};
    }
    return doc.object();
}

bool pruneExpiredChats(QJsonObject &root)
{
    const QJsonObject chats = root.value(u"chats").toObject();
    if (chats.isEmpty()) {
        return false;
    }
    QJsonObject kept;
    bool pruned = false;
    for (auto it = chats.begin(); it != chats.end(); ++it) {
        const QJsonObject entry = it.value().toObject();
        if (entry.value(u"rules").toArray().isEmpty() || isExpiredChat(entry)) {
            pruned = true;
            continue;
        }
        kept.insert(it.key(), entry);
    }
    if (pruned) {
        root.insert(u"chats"_s, kept);
    }
    return pruned;
}

void saveRoot(QJsonObject root)
{
    pruneExpiredChats(root);
    const QString path = AllowRules::filePath();
    // Not written: keep it in memory instead, so the rule still counts.
    const auto keepInMemory = [&root, &path] {
        unsaved() = Unsaved{path, root, true};
    };
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning().noquote() << u"Could not open %1 for writing: %2"_s.arg(path, file.errorString());
        keepInMemory();
        return;
    }
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner); // saved commands can hold secrets
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        qWarning().noquote() << u"Could not save %1: %2"_s.arg(path, file.errorString());
        keepInMemory();
        return;
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    unsaved() = Unsaved{};
}

QStringList keysOf(const QJsonArray &rules)
{
    QStringList keys;
    for (const QJsonValue &v : rules) {
        if (const QString key = v.toObject().value(u"key").toString(); !key.isEmpty()) {
            keys.append(key);
        }
    }
    return keys;
}

bool arrayHasKey(const QJsonArray &rules, const QString &key)
{
    for (const QJsonValue &v : rules) {
        if (v.toObject().value(u"key").toString() == key) {
            return true;
        }
    }
    return false;
}

QJsonArray upsertRule(const QJsonArray &rules, const QString &key, const QString &label)
{
    QJsonArray out;
    const QString shown = label.isEmpty() ? fallbackLabel(key) : label;
    bool replaced = false;
    for (const QJsonValue &v : rules) {
        QJsonObject item = v.toObject();
        if (item.value(u"key").toString() == key) {
            item.insert(u"label"_s, shown);
            out.append(item);
            replaced = true;
        } else {
            out.append(item);
        }
    }
    if (!replaced) {
        out.append(QJsonObject{{u"key"_s, key}, {u"label"_s, shown}});
    }
    return out;
}

QJsonArray dropRule(const QJsonArray &rules, const QString &key)
{
    QJsonArray out;
    for (const QJsonValue &v : rules) {
        if (v.toObject().value(u"key").toString() != key) {
            out.append(v);
        }
    }
    return out;
}

QVariantList rulesToList(const QJsonArray &rules)
{
    QVariantList out;
    for (const QJsonValue &v : rules) {
        const QJsonObject item = v.toObject();
        const QString key = item.value(u"key").toString();
        if (key.isEmpty()) {
            continue;
        }
        const QString label = item.value(u"label").toString();
        out.append(QVariantMap{{u"key"_s, key}, {u"label"_s, label.isEmpty() ? fallbackLabel(key) : label}});
    }
    std::sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(u"label"_s).toString().compare(b.toMap().value(u"label"_s).toString(), Qt::CaseInsensitive) < 0;
    });
    return out;
}
} // namespace

AllowRules::AllowRules(QObject *parent)
    : QObject(parent)
{
    connect(notifier(), &AllowRules::changed, this, &AllowRules::changed);
}

AllowRules::AllowRules(NotifierTag)
    : QObject(nullptr)
{
}

AllowRules *AllowRules::notifier()
{
    static AllowRules *instance = new AllowRules(NotifierTag{});
    return instance;
}

QString AllowRules::filePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/allow-rules.json"_s;
}

bool AllowRules::isChatAllowed(const QString &sessionId, const QString &key)
{
    if (sessionId.isEmpty() || key.isEmpty() || !chatKeys(sessionId).contains(key)) {
        return false;
    }
    markChatUsed(sessionId);
    return true;
}

QStringList AllowRules::chatKeys(const QString &sessionId)
{
    if (sessionId.isEmpty()) {
        return {};
    }
    const QJsonObject chat = loadRoot().value(u"chats").toObject().value(sessionId).toObject();
    if (chat.isEmpty() || isExpiredChat(chat)) {
        return {};
    }
    return keysOf(chat.value(u"rules").toArray());
}

QStringList AllowRules::projectKeys(const QString &folder, const QString &agentId)
{
    const QString clean = cleanFolder(folder);
    if (clean.isEmpty() || agentId.isEmpty()) {
        return {};
    }
    for (const QJsonValue &v : loadRoot().value(u"projects").toArray()) {
        const QJsonObject project = v.toObject();
        if (cleanFolder(project.value(u"folder").toString()) == clean && project.value(u"agent").toString() == agentId) {
            return keysOf(project.value(u"rules").toArray());
        }
    }
    return {};
}

void AllowRules::markChatUsed(const QString &sessionId)
{
    if (sessionId.isEmpty()) {
        return;
    }
    QJsonObject root = loadRoot();
    QJsonObject chats = root.value(u"chats").toObject();
    QJsonObject chat = chats.value(sessionId).toObject();
    // Once a day is enough to keep an active chat's rules.
    const QString today = todayIso();
    if (chat.isEmpty() || chat.value(u"usedAt").toString() == today) {
        return;
    }
    chat.insert(u"usedAt"_s, today);
    chats.insert(sessionId, chat);
    root.insert(u"chats"_s, chats);
    saveRoot(root);
}

bool AllowRules::isProjectAllowed(const QString &folder, const QString &agentId, const QString &key)
{
    const QString clean = cleanFolder(folder);
    if (clean.isEmpty() || agentId.isEmpty() || key.isEmpty()) {
        return false;
    }
    const QJsonArray projects = loadRoot().value(u"projects").toArray();
    for (const QJsonValue &v : projects) {
        const QJsonObject project = v.toObject();
        if (cleanFolder(project.value(u"folder").toString()) == clean && project.value(u"agent").toString() == agentId) {
            return arrayHasKey(project.value(u"rules").toArray(), key);
        }
    }
    return false;
}

void AllowRules::addChatRule(const QString &sessionId, const QString &key, const QString &label)
{
    if (sessionId.isEmpty() || key.isEmpty()) {
        return;
    }
    QJsonObject root = loadRoot();
    QJsonObject chats = root.value(u"chats").toObject();
    QJsonObject chat = chats.value(sessionId).toObject();
    chat.insert(u"usedAt"_s, todayIso());
    chat.insert(u"rules"_s, upsertRule(chat.value(u"rules").toArray(), key, label));
    chats.insert(sessionId, chat);
    root.insert(u"chats"_s, chats);
    saveRoot(root);
    Q_EMIT notifier()->changed();
}

void AllowRules::addProjectRule(const QString &folder, const QString &agentId, const QString &key, const QString &label)
{
    const QString clean = cleanFolder(folder);
    if (clean.isEmpty() || agentId.isEmpty() || key.isEmpty()) {
        return;
    }
    QJsonObject root = loadRoot();
    QJsonArray projects;
    bool updated = false;
    for (const QJsonValue &v : root.value(u"projects").toArray()) {
        QJsonObject project = v.toObject();
        if (cleanFolder(project.value(u"folder").toString()) == clean && project.value(u"agent").toString() == agentId) {
            project.insert(u"folder"_s, clean);
            project.insert(u"rules"_s, upsertRule(project.value(u"rules").toArray(), key, label));
            projects.append(project);
            updated = true;
        } else {
            projects.append(project);
        }
    }
    if (!updated) {
        projects.append(QJsonObject{{u"folder"_s, clean},
                                    {u"agent"_s, agentId},
                                    {u"rules"_s, upsertRule({}, key, label)}});
    }
    root.insert(u"projects"_s, projects);
    saveRoot(root);
    Q_EMIT notifier()->changed();
}

void AllowRules::removeChatRule(const QString &sessionId, const QString &key)
{
    if (sessionId.isEmpty() || key.isEmpty()) {
        return;
    }
    QJsonObject root = loadRoot();
    QJsonObject chats = root.value(u"chats").toObject();
    QJsonObject chat = chats.value(sessionId).toObject();
    const QJsonArray remaining = dropRule(chat.value(u"rules").toArray(), key);
    if (remaining.isEmpty()) {
        chats.remove(sessionId);
    } else {
        chat.insert(u"rules"_s, remaining);
        chats.insert(sessionId, chat);
    }
    root.insert(u"chats"_s, chats);
    saveRoot(root);
    Q_EMIT notifier()->changed();
}

void AllowRules::removeProjectRule(const QString &folder, const QString &agentId, const QString &key)
{
    const QString clean = cleanFolder(folder);
    if (clean.isEmpty() || agentId.isEmpty() || key.isEmpty()) {
        return;
    }
    QJsonObject root = loadRoot();
    QJsonArray projects;
    for (const QJsonValue &v : root.value(u"projects").toArray()) {
        QJsonObject project = v.toObject();
        if (cleanFolder(project.value(u"folder").toString()) == clean && project.value(u"agent").toString() == agentId) {
            const QJsonArray remaining = dropRule(project.value(u"rules").toArray(), key);
            if (!remaining.isEmpty()) {
                project.insert(u"rules"_s, remaining);
                projects.append(project);
            }
        } else {
            projects.append(project);
        }
    }
    root.insert(u"projects"_s, projects);
    saveRoot(root);
    Q_EMIT notifier()->changed();
}

QVariantList AllowRules::projectRules() const
{
    QVariantList out;
    const QJsonArray projects = loadRoot().value(u"projects").toArray();
    for (const QJsonValue &v : projects) {
        const QJsonObject project = v.toObject();
        const QString folder = cleanFolder(project.value(u"folder").toString());
        const QString agent = project.value(u"agent").toString();
        if (folder.isEmpty() || agent.isEmpty()) {
            continue;
        }
        for (const QJsonValue &rv : project.value(u"rules").toArray()) {
            const QJsonObject item = rv.toObject();
            const QString key = item.value(u"key").toString();
            if (key.isEmpty()) {
                continue;
            }
            const QString label = item.value(u"label").toString();
            out.append(QVariantMap{{u"folder"_s, folder},
                                   {u"agent"_s, agent},
                                   {u"key"_s, key},
                                   {u"label"_s, label.isEmpty() ? fallbackLabel(key) : label}});
        }
    }
    std::sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        const QVariantMap ma = a.toMap(), mb = b.toMap();
        if (ma.value(u"folder"_s) != mb.value(u"folder"_s)) {
            return ma.value(u"folder"_s).toString() < mb.value(u"folder"_s).toString();
        }
        if (ma.value(u"agent"_s) != mb.value(u"agent"_s)) {
            return ma.value(u"agent"_s).toString() < mb.value(u"agent"_s).toString();
        }
        return ma.value(u"label"_s).toString().compare(mb.value(u"label"_s).toString(), Qt::CaseInsensitive) < 0;
    });
    return out;
}

QVariantList AllowRules::rulesForChat(const QString &sessionId) const
{
    if (sessionId.isEmpty()) {
        return {};
    }
    const QJsonObject chat = loadRoot().value(u"chats").toObject().value(sessionId).toObject();
    if (chat.isEmpty() || isExpiredChat(chat)) {
        return {};
    }
    return rulesToList(chat.value(u"rules").toArray());
}

QVariantList AllowRules::rulesForProject(const QString &folder, const QString &agentId) const
{
    const QString clean = cleanFolder(folder);
    if (clean.isEmpty() || agentId.isEmpty()) {
        return {};
    }
    const QJsonArray projects = loadRoot().value(u"projects").toArray();
    for (const QJsonValue &v : projects) {
        const QJsonObject project = v.toObject();
        if (cleanFolder(project.value(u"folder").toString()) == clean && project.value(u"agent").toString() == agentId) {
            return rulesToList(project.value(u"rules").toArray());
        }
    }
    return {};
}

int AllowRules::countFor(const QString &sessionId, const QString &folder, const QString &agentId) const
{
    return int(rulesForChat(sessionId).size() + rulesForProject(folder, agentId).size());
}

void AllowRules::removeChat(const QString &sessionId, const QString &key)
{
    removeChatRule(sessionId, key);
}

void AllowRules::removeProject(const QString &folder, const QString &agentId, const QString &key)
{
    removeProjectRule(folder, agentId, key);
}
