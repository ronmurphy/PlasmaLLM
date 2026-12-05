#include "noteboard.h"

#include "agentsession.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace
{
// Delivered notes are kept a while for notes_read's "your last notes"; the
// file stays small.
constexpr int MaxKeptNotes = 200;
constexpr int KeepDays = 7;
constexpr int KeepUserMessagesHours = 24;
}

NoteBoard::NoteBoard(QObject *parent)
    : QObject(parent)
{
}

void NoteBoard::setStartTurns(bool start)
{
    if (start == m_startTurns) {
        return;
    }
    m_startTurns = start;
    Q_EMIT startTurnsChanged();
    Q_EMIT notesChanged(); // waiting notes may go now
}

QString NoteBoard::storePath() const
{
    if (!m_storePath.isEmpty()) {
        return m_storePath;
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + u"/agent-notes.json"_s;
}

void NoteBoard::setStorePath(const QString &path)
{
    if (path == m_storePath) {
        return;
    }
    m_storePath = path;
    m_loaded = false;
    m_notes.clear();
    Q_EMIT storePathChanged();
    Q_EMIT notesChanged();
}

void NoteBoard::join(AgentSession *agent)
{
    if (!agent || m_agents.contains(agent)) {
        return;
    }
    m_agents.append(agent);
    Q_EMIT notesChanged();
}

void NoteBoard::leave(AgentSession *agent)
{
    if (m_agents.removeAll(agent) > 0) {
        Q_EMIT notesChanged();
    }
}

QList<AgentSession *> NoteBoard::agents() const
{
    QList<AgentSession *> list;
    for (const QPointer<AgentSession> &agent : m_agents) {
        if (agent) {
            list.append(agent.data());
        }
    }
    return list;
}

QString NoteBoard::nameOf(const AgentSession *agent) const
{
    QHash<QString, int> seen;
    for (AgentSession *other : agents()) {
        QString base = QFileInfo(QDir::cleanPath(other->workingDirectory())).fileName();
        if (base.isEmpty()) {
            base = u"agent"_s;
        }
        const int n = ++seen[base.toLower()];
        if (other == agent) {
            return n == 1 ? base : u"%1 %2"_s.arg(base).arg(n);
        }
    }
    return {};
}

AgentSession *NoteBoard::agentNamed(const QString &name) const
{
    const QString wanted = name.trimmed();
    for (AgentSession *agent : agents()) {
        if (nameOf(agent).compare(wanted, Qt::CaseInsensitive) == 0) {
            return agent;
        }
    }
    return nullptr;
}

QString NoteBoard::send(AgentSession *from, const QString &to, const QString &text, QStringList *toNames)
{
    const QString body = text.trimmed();
    if (body.isEmpty()) {
        return u"The note is empty."_s;
    }
    if (body.size() > MaxNoteLength) {
        return u"The note is too long (%1 characters; at most %2). Point to a file instead."_s.arg(body.size()).arg(MaxNoteLength);
    }
    AgentSession *recipient = agentNamed(to);
    QStringList others;
    for (AgentSession *agent : agents()) {
        if (agent != from) {
            others.append(nameOf(agent));
        }
    }
    // "all", unless a tab is named that.
    const bool all = !recipient && to.trimmed().compare(AllAgents, Qt::CaseInsensitive) == 0;
    if (all && others.isEmpty()) {
        return u"There are no other agents in this window (no other tabs are open)."_s;
    }
    if (recipient == from && from) {
        return u"That's you. The other agents: %1."_s.arg(others.isEmpty() ? u"none"_s : others.join(u", "_s));
    }
    if (!recipient && !all) {
        return others.isEmpty() ? u"There are no other agents in this window (no other tabs are open)."_s
                                : u"There is no tab named \"%1\". The other agents: %2 (or \"all\" for all of them)."_s.arg(to.trimmed(),
                                                                                                                         others.join(u", "_s));
    }
    load();
    const QStringList names = all ? others : QStringList{nameOf(recipient)};
    for (const QString &name : names) {
        Note note;
        note.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        note.from = from ? nameOf(from) : u"Plasma LLM"_s;
        note.to = name;
        note.text = body;
        note.sentAt = QDateTime::currentDateTime();
        note.toAll = all;
        m_notes.append(note);
    }
    if (toNames) {
        *toNames = names;
    }
    save();
    Q_EMIT notesChanged();
    return {};
}

void NoteBoard::keepFromUser(const AgentSession *to, const QString &text, const QStringList &attachments, const QStringList &toTabs)
{
    const QString name = nameOf(to);
    if (name.isEmpty()) {
        return;
    }
    load();
    Note message;
    message.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.to = name;
    message.text = text;
    message.sentAt = QDateTime::currentDateTime();
    message.fromUser = true;
    message.attachments = attachments;
    message.toTabs = toTabs;
    m_notes.append(message);
    save();
    Q_EMIT notesChanged();
}

QList<NoteBoard::Note> NoteBoard::pendingFor(const AgentSession *agent) const
{
    const_cast<NoteBoard *>(this)->load();
    const QString name = nameOf(agent);
    QList<Note> pending;
    if (name.isEmpty()) {
        return pending;
    }
    for (const Note &note : m_notes) {
        if (!note.delivered && !note.fromUser && note.to.compare(name, Qt::CaseInsensitive) == 0) {
            pending.append(note);
        }
    }
    return pending;
}

QList<NoteBoard::Note> NoteBoard::pendingFromUser(const AgentSession *agent) const
{
    const_cast<NoteBoard *>(this)->load();
    const QString name = nameOf(agent);
    const QDateTime oldest = QDateTime::currentDateTime().addSecs(-KeepUserMessagesHours * 3600);
    QList<Note> pending;
    if (name.isEmpty()) {
        return pending;
    }
    for (const Note &note : m_notes) {
        if (!note.delivered && note.fromUser && note.sentAt >= oldest && note.to.compare(name, Qt::CaseInsensitive) == 0) {
            pending.append(note);
        }
    }
    return pending;
}

void NoteBoard::markDelivered(const QStringList &ids)
{
    bool changed = false;
    for (Note &note : m_notes) {
        if (!note.delivered && ids.contains(note.id)) {
            note.delivered = true;
            changed = true;
        }
    }
    if (changed) {
        save();
        Q_EMIT notesChanged();
    }
}

void NoteBoard::dropFromUser(QObject *agent)
{
    load();
    const QString name = nameOf(qobject_cast<AgentSession *>(agent));
    if (name.isEmpty()) {
        return;
    }
    const qsizetype dropped = m_notes.removeIf([&name](const Note &note) {
        return !note.delivered && note.fromUser && note.to.compare(name, Qt::CaseInsensitive) == 0;
    });
    if (dropped > 0) {
        save();
        Q_EMIT notesChanged();
    }
}

QList<NoteBoard::Note> NoteBoard::sentBy(const AgentSession *agent, int count) const
{
    const_cast<NoteBoard *>(this)->load();
    const QString name = nameOf(agent);
    QList<Note> sent;
    for (auto it = m_notes.crbegin(); it != m_notes.crend() && sent.size() < count; ++it) {
        if (!it->fromUser && it->from.compare(name, Qt::CaseInsensitive) == 0) {
            sent.prepend(*it);
        }
    }
    return sent;
}

void NoteBoard::load()
{
    if (m_loaded) {
        return;
    }
    m_loaded = true;
    QFile file(storePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QDateTime oldest = QDateTime::currentDateTime().addDays(-KeepDays);
    const QJsonArray list = QJsonDocument::fromJson(file.readAll()).object().value(u"notes").toArray();
    for (const QJsonValue &value : list) {
        const QJsonObject o = value.toObject();
        Note note;
        note.id = o.value(u"id").toString();
        note.from = o.value(u"from").toString();
        note.to = o.value(u"to").toString();
        note.text = o.value(u"text").toString();
        note.sentAt = QDateTime::fromString(o.value(u"sentAt").toString(), Qt::ISODate);
        note.delivered = o.value(u"delivered").toBool();
        note.toAll = o.value(u"toAll").toBool();
        note.fromUser = o.value(u"fromUser").toBool();
        for (const QJsonValue &path : o.value(u"attachments").toArray()) {
            note.attachments.append(path.toString());
        }
        for (const QJsonValue &name : o.value(u"toTabs").toArray()) {
            note.toTabs.append(name.toString());
        }
        if (!note.id.isEmpty() && !note.to.isEmpty() && note.sentAt >= oldest) {
            m_notes.append(note);
        }
    }
}

void NoteBoard::save() const
{
    // The oldest go first, delivered ones before those still waiting.
    QList<Note> kept = m_notes;
    for (int i = 0; kept.size() > MaxKeptNotes && i < kept.size();) {
        if (kept.at(i).delivered) {
            kept.removeAt(i);
        } else {
            ++i;
        }
    }
    while (kept.size() > MaxKeptNotes) {
        kept.removeFirst();
    }
    const_cast<NoteBoard *>(this)->m_notes = kept;
    QJsonArray list;
    for (const Note &note : kept) {
        QJsonObject entry{
            {u"id"_s, note.id},
            {u"from"_s, note.from},
            {u"to"_s, note.to},
            {u"text"_s, note.text},
            {u"sentAt"_s, note.sentAt.toString(Qt::ISODate)},
            {u"delivered"_s, note.delivered},
        };
        if (note.toAll) {
            entry.insert(u"toAll"_s, true);
        }
        if (note.fromUser) {
            entry.insert(u"fromUser"_s, true);
            entry.insert(u"attachments"_s, QJsonArray::fromStringList(note.attachments));
            if (!note.toTabs.isEmpty()) {
                entry.insert(u"toTabs"_s, QJsonArray::fromStringList(note.toTabs));
            }
        }
        list.append(entry);
    }
    const QString path = storePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject{{u"notes"_s, list}}).toJson(QJsonDocument::Compact));
        file.commit();
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner); // the agents' own
    }
}
