#include "chatmemory.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
constexpr qsizetype MaxBookmarksPerFolder = 200;
constexpr qsizetype MaxRemoteMessagesPerChat = 1000;
}

QString ChatMemory::filePath()
{
    // GenericDataLocation, not AppDataLocation: the app's other files (the
    // journal, the code map's answers) are kept beside it.
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/chats.json"_s;
}

QString ChatMemory::key(const QString &folder)
{
    return QDir::cleanPath(folder);
}

QJsonObject ChatMemory::load()
{
    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

void ChatMemory::save(const QJsonObject &root)
{
    const QString path = filePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.commit();
}

QSet<QString> ChatMemory::idsOf(const QString &field, const QString &sessionId)
{
    QSet<QString> out;
    const QJsonArray ids = load().value(field).toObject().value(sessionId).toArray();
    for (const QJsonValue &v : ids) {
        out.insert(v.toString());
    }
    return out;
}

void ChatMemory::addId(const QString &field, const QString &sessionId, const QString &id)
{
    if (sessionId.isEmpty() || id.isEmpty()) {
        return;
    }
    QJsonObject root = load();
    QJsonObject chats = root.value(field).toObject();
    QJsonArray ids = chats.value(sessionId).toArray();
    if (ids.contains(id)) {
        return;
    }
    ids.append(id);
    while (ids.size() > MaxRemoteMessagesPerChat) {
        ids.removeFirst();
    }
    chats.insert(sessionId, ids);
    root.insert(field, chats);
    save(root);
}

QSet<QString> ChatMemory::remoteMessages(const QString &sessionId)
{
    return idsOf(u"remoteMessages"_s, sessionId);
}

void ChatMemory::addRemoteMessage(const QString &sessionId, const QString &messageId)
{
    addId(u"remoteMessages"_s, sessionId, messageId);
}

QSet<QString> ChatMemory::steeredMessages(const QString &sessionId)
{
    return idsOf(u"steeredMessages"_s, sessionId);
}

void ChatMemory::addSteeredMessage(const QString &sessionId, const QString &key)
{
    addId(u"steeredMessages"_s, sessionId, key);
}

QString ChatMemory::steeredKey(const QString &text)
{
    // A hash, not the words: the file keeps no copy of what was said.
    return QString::fromLatin1(QCryptographicHash::hash(text.trimmed().toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
}

namespace
{
QString lastField(const QString &agent)
{
    return agent.isEmpty() || agent == u"claude-acp"_s ? u"last"_s : QString(u"last:"_s + agent);
}
}

QString ChatMemory::lastChat(const QString &folder, const QString &agent)
{
    return load().value(u"folders").toObject().value(key(folder)).toObject().value(lastField(agent)).toString();
}

void ChatMemory::setLastChat(const QString &folder, const QString &sessionId, const QString &agent)
{
    if (folder.isEmpty() || sessionId.isEmpty()) {
        return;
    }
    QJsonObject root = load();
    QJsonObject folders = root.value(u"folders").toObject();
    QJsonObject entry = folders.value(key(folder)).toObject();
    if (entry.value(lastField(agent)).toString() == sessionId) {
        return;
    }
    entry.insert(lastField(agent), sessionId);
    folders.insert(key(folder), entry);
    root.insert(u"folders"_s, folders);
    save(root);
}

void ChatMemory::forgetLastChat(const QString &folder, const QString &sessionId, const QString &agent)
{
    QJsonObject root = load();
    QJsonObject folders = root.value(u"folders").toObject();
    QJsonObject entry = folders.value(key(folder)).toObject();
    if (entry.value(lastField(agent)).toString() != sessionId) {
        return;
    }
    entry.remove(lastField(agent));
    folders.insert(key(folder), entry);
    root.insert(u"folders"_s, folders);
    save(root);
}

QString ChatMemory::folderValue(const QString &folder, const QString &name)
{
    return load().value(u"folders").toObject().value(key(folder)).toObject().value(name).toString();
}

void ChatMemory::setFolderValue(const QString &folder, const QString &name, const QString &value)
{
    if (folder.isEmpty() || name == u"last"_s || name == u"bookmarks"_s) {
        return;
    }
    QJsonObject root = load();
    QJsonObject folders = root.value(u"folders").toObject();
    QJsonObject entry = folders.value(key(folder)).toObject();
    if (entry.value(name).toString() == value) {
        return;
    }
    if (value.isEmpty()) {
        entry.remove(name);
    } else {
        entry.insert(name, value);
    }
    folders.insert(key(folder), entry);
    root.insert(u"folders"_s, folders);
    save(root);
}

namespace
{
QString optionsField(const QString &agent)
{
    return u"options:"_s + (agent.isEmpty() ? u"claude-acp"_s : agent);
}
}

QJsonObject ChatMemory::agentOptions(const QString &folder, const QString &agent)
{
    return load().value(u"folders").toObject().value(key(folder)).toObject().value(optionsField(agent)).toObject();
}

void ChatMemory::setAgentOption(const QString &folder, const QString &agent, const QString &configId, const QJsonValue &value)
{
    if (folder.isEmpty() || configId.isEmpty()) {
        return;
    }
    QJsonObject root = load();
    QJsonObject folders = root.value(u"folders").toObject();
    QJsonObject entry = folders.value(key(folder)).toObject();
    QJsonObject options = entry.value(optionsField(agent)).toObject();
    if (options.value(configId) == value) {
        return;
    }
    options.insert(configId, value);
    entry.insert(optionsField(agent), options);
    folders.insert(key(folder), entry);
    root.insert(u"folders"_s, folders);
    save(root);
}

QStringList ChatMemory::folders()
{
    return load().value(u"folders").toObject().keys();
}

QStringList ChatMemory::bookmarks(const QString &folder)
{
    QStringList out;
    const QJsonArray ids = load().value(u"folders").toObject().value(key(folder)).toObject().value(u"bookmarks").toArray();
    for (const QJsonValue &v : ids) {
        out.append(v.toString());
    }
    return out;
}

void ChatMemory::setBookmarked(const QString &folder, const QString &sessionId, bool bookmarked)
{
    if (folder.isEmpty() || sessionId.isEmpty()) {
        return;
    }
    QJsonObject root = load();
    QJsonObject folders = root.value(u"folders").toObject();
    QJsonObject entry = folders.value(key(folder)).toObject();
    QStringList ids;
    for (const QJsonValue &v : entry.value(u"bookmarks").toArray()) {
        ids.append(v.toString());
    }
    ids.removeAll(sessionId);
    if (bookmarked) {
        ids.prepend(sessionId);
    }
    while (ids.size() > MaxBookmarksPerFolder) {
        ids.removeLast();
    }
    entry.insert(u"bookmarks"_s, QJsonArray::fromStringList(ids));
    folders.insert(key(folder), entry);
    root.insert(u"folders"_s, folders);
    save(root);
}
