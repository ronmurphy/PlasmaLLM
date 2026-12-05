// Files for devices (companion protocol 31; the user's go, 2026-12-05, for a
// companion app that keeps a folder a character): _plasmallm/put_file saves
// a file a device sends (a phone's screenshot, notes) into the folder of a
// chat open in the window, or a folder in it; _plasmallm/journal reads a
// folder's project journal, as the Journal side tab shows it; and
// session/new can have its folder made (makeChatFolder). A device could
// already ask the agent to write there; this saves what the agent can't, a
// picture it has only seen.

#include "journal.h"
#include "phonehost.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QWebSocket>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InvalidParamsCode = -32602;
constexpr int InternalErrorCode = -32603;
// Decoded; a message is at most 64 MB, of base64.
constexpr qint64 MaxPutBytes = 32 * 1024 * 1024;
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
    AgentSession *own = client != m_clients.end() ? tabOf(*client) : m_session.data();
    QString path = homeExpanded(params.value(u"path").toString().trimmed());
    const QJsonValue data = params.value(u"data");
    if (path.isEmpty() || !data.isString()) {
        sendError(socket, id, InvalidParamsCode, u"Give the file's path and its data, in base64."_s, u"invalid_params"_s);
        return;
    }
    // A relative path is in the device's tab's folder.
    if (QFileInfo(path).isRelative()) {
        if (!own || own->currentCwd().isEmpty()) {
            sendError(socket, id, InvalidParamsCode, u"No chat is open to save the file in."_s, u"no_folder"_s);
            return;
        }
        path = own->currentCwd() + u'/' + path;
    }
    path = QDir::cleanPath(path);

    // The folder of a chat open in the window that holds it, the deepest.
    QList<QPointer<AgentSession>> tabs = m_tabSessions;
    if (tabs.isEmpty()) {
        tabs << m_session;
    }
    QString base;
    AgentSession *baseTab = nullptr;
    for (const QPointer<AgentSession> &tab : std::as_const(tabs)) {
        const QString cwd = tab ? QDir::cleanPath(tab->currentCwd()) : QString();
        if (!cwd.isEmpty() && inside(path, cwd) && cwd.size() > base.size()) {
            base = cwd;
            baseTab = tab;
        }
    }
    if (base.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, u"Only into the folder of a chat open in Plasma LLM, or a folder in it: "_s + path,
                  u"outside_folder"_s);
        return;
    }
    if (hiddenBelow(path, base)) {
        sendError(socket, id, InvalidParamsCode, u"Not into a hidden file or folder (one starting with a dot): "_s + path,
                  u"hidden_path"_s);
        return;
    }
    const QString realBase = QFileInfo(base).canonicalFilePath();
    const QString real = realNearest(path);
    const QFileInfo target(path);
    if (realBase.isEmpty() || real.isEmpty() || (real != realBase && !inside(real, realBase)) || target.isSymLink()) {
        sendError(socket, id, InvalidParamsCode, u"That path leads out of the chat's folder: "_s + path, u"outside_folder"_s);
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
    if (encoded.size() > MaxPutBytes / 3 * 4 + 4) {
        sendError(socket, id, InvalidParamsCode, u"The file is over %1 MB."_s.arg(MaxPutBytes / 1024 / 1024), u"too_big"_s);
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
    note(u"%1 saved %2 (%3 bytes)"_s.arg(client != m_clients.end() ? client->device : u"A device"_s, path).arg(decoded.decoded.size()), baseTab);
    sendResult(socket, id, QJsonObject{{u"path"_s, path}, {u"bytes"_s, decoded.decoded.size()}, {u"replaced"_s, existed}});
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
