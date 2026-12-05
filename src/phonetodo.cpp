// A project's to-do list for devices (companion protocol 17, read only):
// _plasmallm/todo answers with TASKLIST.md in a folder, read by the same
// parser as the To do tab and the agent's tools (src/todolist.cpp), so both
// apps agree on the format; _plasmallm/todo_changed tells a device that a
// list it read has changed (an agent's todo_add, the user's edit, another
// device), so it asks again. Only TASKLIST.md, in a folder a device could
// open a chat in.

#include "phonehost.h"
#include "todolist.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QWebSocket>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InvalidParamsCode = -32602;
constexpr int InternalErrorCode = -32603;
constexpr qint64 MaxTodoBytes = 256 * 1024;
constexpr int MaxTodoFolders = 8; // watched for each device: the latest it read
constexpr int TodoSettleMs = 300; // a save is often several changes

// What a list looked like, to tell its own change from another file's in
// its folder.
QString todoStamp(const QString &folder)
{
    const QFileInfo info(Todo::filePath(folder));
    return info.isFile() ? u"%1:%2"_s.arg(info.lastModified().toMSecsSinceEpoch()).arg(info.size()) : u"none"_s;
}
}

void PhoneHost::onTodoRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    // An empty folder means the device's tab's (version 25) or the front
    // tab's, as for session/new.
    QString cwd = params.value(u"cwd").toString().trimmed();
    if (cwd == u"~"_s || cwd.startsWith(u"~/"_s)) {
        cwd = QDir::homePath() + cwd.mid(1);
    }
    const AgentSession *tab = client != m_clients.end() ? tabOf(*client) : m_session.data();
    cwd = cwd.isEmpty() ? (tab ? tab->currentCwd() : QString()) : QDir::cleanPath(cwd);
    if (cwd.isEmpty() || !QFileInfo(cwd).isAbsolute() || !QFileInfo(cwd).isDir()) {
        sendError(socket, id, InvalidParamsCode, u"No such folder on the computer: "_s + cwd, u"no_folder"_s);
        return;
    }
    const QString path = Todo::filePath(cwd);
    QJsonObject result{{u"cwd"_s, cwd}, {u"path"_s, path}};
    const QFileInfo info(path);
    if (!info.isFile()) {
        result.insert(u"exists"_s, false);
        result.insert(u"modified"_s, QJsonValue::Null);
        result.insert(u"rows"_s, QJsonArray());
        result.insert(u"markdown"_s, u""_s);
    } else if (info.size() > MaxTodoBytes) {
        sendError(socket, id, InvalidParamsCode, u"The to-do list is over %1 KB."_s.arg(MaxTodoBytes / 1024), u"too_big"_s);
        return;
    } else {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            sendError(socket, id, InternalErrorCode, u"Couldn't read %1: %2"_s.arg(path, file.errorString()), u"unreadable"_s);
            return;
        }
        const QString markdown = QString::fromUtf8(file.read(MaxTodoBytes + 1));
        QJsonArray rows;
        for (const Todo::Row &row : Todo::parse(markdown)) {
            if (row.heading) {
                rows.append(QJsonObject{{u"heading"_s, true}, {u"level"_s, row.level}, {u"text"_s, row.text}});
            } else {
                rows.append(QJsonObject{
                    {u"done"_s, row.done},
                    {u"text"_s, row.text},
                    {u"section"_s, row.section.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(row.section)},
                    {u"line"_s, row.firstLine + 1},
                });
            }
        }
        result.insert(u"exists"_s, true);
        result.insert(u"modified"_s, info.lastModified().toOffsetFromUtc(info.lastModified().offsetFromUtc()).toString(Qt::ISODate));
        result.insert(u"rows"_s, rows);
        result.insert(u"markdown"_s, markdown);
    }
    // Watched from now on for this device, the latest few it read.
    if (client != m_clients.end()) {
        client->todoFolders.removeAll(cwd);
        client->todoFolders.append(cwd);
        while (client->todoFolders.size() > MaxTodoFolders) {
            client->todoFolders.removeFirst();
        }
    }
    m_todoStamps.insert(cwd, todoStamp(cwd));
    watchTodoFolders();
    sendResult(socket, id, result);
}

void PhoneHost::watchTodoFolders()
{
    if (!m_todoWatcher) {
        m_todoWatcher = new QFileSystemWatcher(this);
        m_todoTimer.setSingleShot(true);
        m_todoTimer.setInterval(TodoSettleMs);
        // The file for an edit in place; its folder for a new file, a delete,
        // or a save that replaces it (which also ends the file's watch).
        const auto changed = [this](const QString &path) {
            m_todoChanged.insert(QFileInfo(path).isDir() ? QDir::cleanPath(path) : QFileInfo(path).absolutePath());
            m_todoTimer.start();
        };
        connect(m_todoWatcher, &QFileSystemWatcher::fileChanged, this, changed);
        connect(m_todoWatcher, &QFileSystemWatcher::directoryChanged, this, changed);
        connect(&m_todoTimer, &QTimer::timeout, this, &PhoneHost::sendTodoChanged);
    }
    QSet<QString> wanted;
    for (const Client &client : std::as_const(m_clients)) {
        for (const QString &folder : client.todoFolders) {
            wanted.insert(folder);
        }
    }
    QStringList add;
    for (const QString &folder : std::as_const(wanted)) {
        add.append(folder);
        if (QFileInfo(Todo::filePath(folder)).isFile()) {
            add.append(Todo::filePath(folder));
        }
    }
    QStringList remove;
    for (const QStringList &watched : {m_todoWatcher->files(), m_todoWatcher->directories()}) {
        for (const QString &path : watched) {
            if (!add.contains(path)) {
                remove.append(path);
            }
        }
    }
    if (!remove.isEmpty()) {
        m_todoWatcher->removePaths(remove);
    }
    const QStringList watching = m_todoWatcher->files() + m_todoWatcher->directories();
    add.removeIf([&watching](const QString &path) {
        return watching.contains(path);
    });
    if (!add.isEmpty()) {
        m_todoWatcher->addPaths(add);
    }
}

void PhoneHost::sendTodoChanged()
{
    const QSet<QString> folders = std::exchange(m_todoChanged, {});
    // A folder changes for many reasons; only its list matters. Each list's
    // last-seen state tells a real change from another file's.
    QSet<QString> changed;
    for (const QString &folder : folders) {
        const QString stamp = todoStamp(folder);
        if (m_todoStamps.value(folder) != stamp) {
            m_todoStamps.insert(folder, stamp);
            changed.insert(folder);
        }
    }
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        for (const QString &folder : it->todoFolders) {
            if (changed.contains(folder)) {
                sendNotification(it.key(), u"_plasmallm/todo_changed"_s, QJsonObject{{u"cwd"_s, folder}});
            }
        }
    }
    watchTodoFolders(); // a replaced file needs watching again
}
