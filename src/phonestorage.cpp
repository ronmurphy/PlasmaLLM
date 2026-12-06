// Files for devices (companion protocol 31; the user's go, 2026-12-05, for a
// companion app that keeps a folder a character): _plasmallm/put_file saves
// a file a device sends (a phone's screenshot, notes) into the folder of a
// chat open in the window, or a folder in it; _plasmallm/journal reads a
// folder's project journal, as the Journal side tab shows it; and
// session/new can have its folder made (makeChatFolder). A device could
// already ask the agent to write there; this saves what the agent can't, a
// picture it has only seen. Version 33 (the user's go, 2026-12-05): the
// other way, _plasmallm/get_file and _plasmallm/list_files, so a device
// shows what the agent saved there. Files never go through the agent (the
// user: tokens would be eaten up far too quickly), only this connection.

#include "journal.h"
#include "phonehost.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QWebSocket>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InvalidParamsCode = -32602;
constexpr int InternalErrorCode = -32603;
// Decoded, either way; a message is at most 64 MB, of base64.
constexpr qint64 MaxFileBytes = 32 * 1024 * 1024;
// A folder's list (list_files), with its folders when recursive.
constexpr qsizetype MaxListedEntries = 2000;
constexpr int DefaultJournalEntries = 20;
constexpr int MaxJournalEntries = 100;

QString homeExpanded(const QString &path)
{
    return path == u"~"_s || path.startsWith(u"~/"_s) ? QDir::homePath() + path.mid(1) : path;
}

// Below `folder` (both clean and absolute).
bool inside(const QString &path, const QString &folder)
{
    return path.startsWith(folder == u"/"_s ? folder : folder + u'/') && path != folder;
}

// A part below `folder` that starts with a dot (.git, .claude, .env): left
// alone, as they hold settings and history, not the user's files.
bool hiddenBelow(const QString &path, const QString &folder)
{
    const QStringList parts = path.mid(folder.size()).split(u'/', Qt::SkipEmptyParts);
    return std::any_of(parts.cbegin(), parts.cend(), [](const QString &part) {
        return part.startsWith(u'.');
    });
}

// The real folder `path` would be made in: its nearest part that exists,
// with links followed, so a link can't lead out.
QString realNearest(QString path)
{
    while (!QFileInfo::exists(path) && path != QFileInfo(path).path()) {
        path = QFileInfo(path).path();
    }
    return QFileInfo(path).canonicalFilePath();
}

QString modifiedText(const QFileInfo &info)
{
    return info.lastModified().toUTC().toString(Qt::ISODateWithMs);
}

// An optional whole number of at least `least` in params (offset, length).
bool readCount(const QJsonObject &params, const QString &key, qint64 least, qint64 &count)
{
    const QJsonValue value = params.value(key);
    if (value.isUndefined() || value.isNull()) {
        return true;
    }
    if (!value.isDouble() || value.toDouble() != double(value.toInteger()) || value.toInteger() < least) {
        return false;
    }
    count = value.toInteger();
    return true;
}
}

PhoneHost::DevicePath PhoneHost::devicePath(QWebSocket *socket, const QString &requested)
{
    DevicePath where;
    const auto refuse = [&where](const QString &reason, const QString &message) {
        where.reason = reason;
        where.message = message;
        return where;
    };
    const auto client = m_clients.find(socket);
    AgentSession *own = client != m_clients.end() ? tabOf(*client) : m_session.data();
    QString path = homeExpanded(requested.trimmed());
    // A relative path (or none) is in the device's tab's folder.
    if (path.isEmpty() || QFileInfo(path).isRelative()) {
        if (!own || own->currentCwd().isEmpty()) {
            return refuse(u"no_folder"_s, u"No chat is open in this device's tab, for a path in its folder."_s);
        }
        path = own->currentCwd() + u'/' + path;
    }
    where.path = QDir::cleanPath(path);

    // The folder of a chat open in the window that holds it, the deepest.
    QList<QPointer<AgentSession>> tabs = m_tabSessions;
    if (tabs.isEmpty()) {
        tabs << m_session;
    }
    for (const QPointer<AgentSession> &tab : std::as_const(tabs)) {
        const QString cwd = tab ? QDir::cleanPath(tab->currentCwd()) : QString();
        if (!cwd.isEmpty() && (where.path == cwd || inside(where.path, cwd)) && cwd.size() > where.base.size()) {
            where.base = cwd;
            where.tab = tab;
        }
    }
    if (where.base.isEmpty()) {
        return refuse(u"outside_folder"_s, u"Only in the folder of a chat open in Plasma LLM, or a folder in it: "_s + where.path);
    }
    if (hiddenBelow(where.path, where.base)) {
        return refuse(u"hidden_path"_s, u"Not a hidden file or folder (one starting with a dot): "_s + where.path);
    }
    // Followed through its links, it stays in the chat's folder and out of
    // its hidden ones.
    const QString realBase = QFileInfo(where.base).canonicalFilePath();
    const QString real = realNearest(where.path);
    if (realBase.isEmpty() || real.isEmpty() || (real != realBase && !inside(real, realBase))) {
        return refuse(u"outside_folder"_s, u"That path leads out of the chat's folder: "_s + where.path);
    }
    if (hiddenBelow(real, realBase)) {
        return refuse(u"hidden_path"_s, u"That path leads into a hidden file or folder: "_s + where.path);
    }
    return where;
}

QString PhoneHost::makeChatFolder(const QString &cwd)
{
    const QString home = QDir::cleanPath(QDir::homePath());
    const QString folder = QDir::cleanPath(homeExpanded(cwd));
    if (folder.isEmpty() || QFileInfo::exists(folder)) {
        return {};
    }
    const QString realHome = QFileInfo(home).canonicalFilePath();
    const QString real = realNearest(folder);
    if (!QFileInfo(folder).isAbsolute() || !inside(folder, home) || hiddenBelow(folder, home) || real.isEmpty()
        || (real != realHome && !inside(real, realHome))) {
        return u"Plasma LLM makes a chat's folder only inside the home folder, and not in a hidden one: "_s + folder;
    }
    if (!QDir().mkpath(folder)) {
        return u"Couldn't make the folder "_s + folder;
    }
    return {};
}

void PhoneHost::onPutFileRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    const QJsonValue data = params.value(u"data");
    if (params.value(u"path").toString().trimmed().isEmpty() || !data.isString()) {
        sendError(socket, id, InvalidParamsCode, u"Give the file's path and its data, in base64."_s, u"invalid_params"_s);
        return;
    }
    const DevicePath where = devicePath(socket, params.value(u"path").toString());
    if (!where.reason.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, where.message, where.reason);
        return;
    }
    const QString &path = where.path;
    const QFileInfo target(path);
    if (target.isSymLink()) {
        sendError(socket, id, InvalidParamsCode, u"Not over a link: "_s + path, u"outside_folder"_s);
        return;
    }
    if (target.isDir()) {
        sendError(socket, id, InvalidParamsCode, u"That's a folder: "_s + path, u"invalid_params"_s);
        return;
    }
    const bool existed = target.exists();
    if (existed && !params.value(u"overwrite").toBool()) {
        sendError(socket, id, InvalidParamsCode, u"There's a file there already: "_s + path, u"exists"_s);
        return;
    }
    const QByteArray encoded = data.toString().toLatin1();
    if (encoded.size() > MaxFileBytes / 3 * 4 + 4) {
        sendError(socket, id, InvalidParamsCode, u"The file is over %1 MB."_s.arg(MaxFileBytes / 1024 / 1024), u"too_big"_s);
        return;
    }
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        sendError(socket, id, InvalidParamsCode, u"The data isn't base64."_s, u"invalid_params"_s);
        return;
    }
    QSaveFile file(path);
    if (!QDir().mkpath(target.path()) || !file.open(QIODevice::WriteOnly) || file.write(decoded.decoded) != decoded.decoded.size() || !file.commit()) {
        sendError(socket, id, InternalErrorCode, u"Couldn't save %1: %2"_s.arg(path, file.errorString()), u"unwritable"_s);
        return;
    }
    note(u"%1 saved %2 (%3 bytes)"_s.arg(client != m_clients.end() ? client->device : u"A device"_s, path).arg(decoded.decoded.size()), where.tab);
    sendResult(socket, id, QJsonObject{{u"path"_s, path}, {u"bytes"_s, decoded.decoded.size()}, {u"replaced"_s, existed}});
}

void PhoneHost::onGetFileRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    qint64 offset = 0;
    qint64 length = -1;
    if (params.value(u"path").toString().trimmed().isEmpty() || !readCount(params, u"offset"_s, 0, offset)
        || !readCount(params, u"length"_s, 1, length) || length > MaxFileBytes) {
        sendError(socket, id, InvalidParamsCode, u"Give the file's path, and an offset and length in bytes if you want a part of it (at most 32 MB)."_s,
                  u"invalid_params"_s);
        return;
    }
    const DevicePath where = devicePath(socket, params.value(u"path").toString());
    if (!where.reason.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, where.message, where.reason);
        return;
    }
    const QFileInfo info(where.path);
    if (!info.exists()) {
        sendError(socket, id, InvalidParamsCode, u"No such file: "_s + where.path, u"not_found"_s);
        return;
    }
    if (info.isDir()) {
        sendError(socket, id, InvalidParamsCode, u"That's a folder: "_s + where.path, u"invalid_params"_s);
        return;
    }
    const qint64 size = info.size();
    if (offset > size) {
        sendError(socket, id, InvalidParamsCode, u"The file has only %1 bytes."_s.arg(size), u"invalid_params"_s);
        return;
    }
    if (length < 0 && size - offset > MaxFileBytes) {
        sendError(socket, id, InvalidParamsCode,
                  u"The file is over %1 MB: ask for it in parts, with offset and length."_s.arg(MaxFileBytes / 1024 / 1024), u"too_big"_s);
        return;
    }
    const qint64 wanted = std::min(length < 0 ? size - offset : length, size - offset);
    QFile file(where.path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) || !file.seek(offset) || (bytes = file.read(wanted)).size() != wanted) {
        sendError(socket, id, InternalErrorCode, u"Couldn't read %1: %2"_s.arg(where.path, file.errorString()), u"unreadable"_s);
        return;
    }
    if (offset == 0) {
        note(u"%1 copied %2 (%3 bytes)"_s.arg(client != m_clients.end() ? client->device : u"A device"_s, where.path).arg(size), where.tab);
    }
    sendResult(socket,
               id,
               QJsonObject{{u"path"_s, where.path},
                           {u"bytes"_s, size},
                           {u"modified"_s, modifiedText(info)},
                           {u"offset"_s, offset},
                           {u"data"_s, QString::fromLatin1(bytes.toBase64())}});
}

void PhoneHost::onListFilesRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const DevicePath where = devicePath(socket, params.value(u"path").toString());
    if (!where.reason.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, where.message, where.reason);
        return;
    }
    const QFileInfo info(where.path);
    if (!info.exists()) {
        sendError(socket, id, InvalidParamsCode, u"No such folder: "_s + where.path, u"not_found"_s);
        return;
    }
    if (!info.isDir()) {
        sendError(socket, id, InvalidParamsCode, u"That's a file: "_s + where.path, u"invalid_params"_s);
        return;
    }
    if (!info.isReadable() || !info.isExecutable()) {
        sendError(socket, id, InternalErrorCode, u"Not allowed to open "_s + where.path, u"unreadable"_s);
        return;
    }
    const bool recursive = params.value(u"recursive").toBool();
    const QString realBase = QFileInfo(where.base).canonicalFilePath();
    QJsonArray entries;
    bool truncated = false;
    // Breadth first: the folder's own entries, then each folder's in turn.
    QStringList folders{QString()};
    while (!folders.isEmpty() && !truncated) {
        const QString relative = folders.takeFirst();
        const QDir dir(relative.isEmpty() ? where.path : where.path + u'/' + relative);
        const QFileInfoList found = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo &entry : found) {
            if (entry.fileName().startsWith(u'.')) {
                continue;
            }
            // A link is listed only when it stays in the chat's folder, out
            // of its hidden ones, as get_file would read it; never followed
            // into, so there's no loop.
            if (entry.isSymLink()) {
                const QString real = entry.canonicalFilePath();
                if (real.isEmpty() || (real != realBase && !inside(real, realBase)) || hiddenBelow(real, realBase)) {
                    continue;
                }
            }
            if (entries.size() >= MaxListedEntries) {
                truncated = true;
                break;
            }
            const QString name = relative.isEmpty() ? entry.fileName() : relative + u'/' + entry.fileName();
            const bool folder = entry.isDir();
            QJsonObject item{{u"name"_s, name}, {u"type"_s, folder ? u"folder"_s : u"file"_s}, {u"modified"_s, modifiedText(entry)}};
            if (!folder) {
                item.insert(u"bytes"_s, entry.size());
            }
            entries.append(item);
            if (folder && recursive && !entry.isSymLink()) {
                folders.append(name);
            }
        }
    }
    sendResult(socket, id, QJsonObject{{u"path"_s, where.path}, {u"entries"_s, entries}, {u"truncated"_s, truncated}});
}

void PhoneHost::onJournalRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    const AgentSession *own = client != m_clients.end() ? tabOf(*client) : m_session.data();
    // An empty folder means the device's tab's, as for the to-do list.
    QString cwd = homeExpanded(params.value(u"cwd").toString().trimmed());
    cwd = cwd.isEmpty() ? (own ? own->currentCwd() : QString()) : QDir::cleanPath(cwd);
    if (cwd.isEmpty() || !QFileInfo(cwd).isAbsolute() || !QFileInfo(cwd).isDir()) {
        sendError(socket, id, InvalidParamsCode, u"No such folder on the computer: "_s + cwd, u"no_folder"_s);
        return;
    }
    const int limit = qBound(1, params.value(u"limit").toInt(DefaultJournalEntries), MaxJournalEntries);
    const QString folder = Journal::folderFor(cwd);
    const QList<Journal::Entry> entries = Journal::read(folder);
    QJsonArray newest;
    for (qsizetype i = entries.size() - 1; i >= 0 && newest.size() < limit; --i) {
        const Journal::Entry &entry = entries.at(i);
        newest.append(QJsonObject{{u"day"_s, entry.day},
                                  {u"time"_s, entry.time},
                                  {u"source"_s, entry.source},
                                  {u"chatId"_s, entry.chatId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(entry.chatId)},
                                  {u"text"_s, entry.text}});
    }
    sendResult(socket,
               id,
               QJsonObject{{u"cwd"_s, cwd}, {u"project"_s, Journal::projectOf(folder)}, {u"total"_s, entries.size()}, {u"entries"_s, newest}});
}
