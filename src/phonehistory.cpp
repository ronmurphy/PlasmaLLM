// A chat's history for devices (companion protocol 22, TASKLIST item 34):
// all of it, as before, or only its last messages, with earlier pages when
// the device asks for them (_plasmallm/history). As agreed with DroidACP:
// pages are whole turns, cut only before a user's message, so no tool update
// loses its tool call and no reply its prompt; N counts the user's messages
// and the agent's replies (one each, whatever their parts); a page stops at
// about 4 MB but always holds a whole turn. Everything goes out through the
// device's paced outbox (sendJson), so a long chat can't hold up its pongs.

#include "agentsession.h"
#include "phonehost.h"

#include <QJsonDocument>
#include <QMap>
#include <QWebSocket>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr qint64 MaxPageBytes = 4 * 1024 * 1024;
constexpr int DefaultPageMessages = 50;
constexpr int InvalidParamsCode = -32602;

QJsonObject updateAt(const QJsonArray &log, qsizetype i)
{
    return log.at(i).toObject().value(u"update").toObject();
}

bool isMessage(const QJsonObject &update)
{
    const QString type = update.value(u"sessionUpdate").toString();
    return type == u"user_message_chunk"_s || type == u"agent_message_chunk"_s;
}

// The first entry of a message, the user's or the agent's: its text and
// pictures can be entries in a row with the same messageId.
bool startsMessage(const QJsonArray &log, qsizetype i)
{
    const QJsonObject update = updateAt(log, i);
    if (!isMessage(update)) {
        return false;
    }
    if (i == 0) {
        return true;
    }
    const QJsonObject before = updateAt(log, i - 1);
    return before.value(u"sessionUpdate") != update.value(u"sessionUpdate") || before.value(u"messageId") != update.value(u"messageId");
}

bool startsTurn(const QJsonArray &log, qsizetype i)
{
    return updateAt(log, i).value(u"sessionUpdate").toString() == u"user_message_chunk"_s && startsMessage(log, i);
}

qsizetype messagesIn(const QJsonArray &log, qsizetype from, qsizetype to)
{
    qsizetype count = 0;
    for (qsizetype i = from; i < to; ++i) {
        count += startsMessage(log, i) ? 1 : 0;
    }
    return count;
}

// Where the page ending before `end` starts: whole turns, back until it has
// `limit` messages or would pass MaxPageBytes, and at least one turn.
qsizetype pageStart(const QJsonArray &log, qsizetype end, int limit)
{
    qsizetype start = end;
    qsizetype messages = 0;
    qint64 bytes = 0;
    while (start > 0) {
        qsizetype turn = start - 1;
        while (turn > 0 && !startsTurn(log, turn)) {
            --turn;
        }
        qsizetype turnMessages = 0;
        qint64 turnBytes = 0;
        for (qsizetype i = turn; i < start; ++i) {
            turnMessages += startsMessage(log, i) ? 1 : 0;
            turnBytes += QJsonDocument(log.at(i).toObject()).toJson(QJsonDocument::Compact).size();
        }
        if (start < end && (messages >= limit || bytes + turnBytes > MaxPageBytes)) {
            break;
        }
        start = turn;
        messages += turnMessages;
        bytes += turnBytes;
    }
    return start;
}

QString planKey(const QJsonObject &update)
{
    const QJsonObject plan = update.value(u"plan").toObject();
    for (const QJsonValue &id : {update.value(u"planId"), update.value(u"id"), plan.value(u"planId"), plan.value(u"id")}) {
        if (!id.toString().isEmpty()) {
            return id.toString();
        }
    }
    return {}; // ACP's one plan
}

// The latest state from before a cut, which a shortened history starts with
// (in the order it came): each plan's last update, unless it was removed, and
// the last commands, mode, options, title and usage (the context bar).
QList<qsizetype> stateBefore(const QJsonArray &log, qsizetype start)
{
    static const QStringList latest{u"available_commands_update"_s, u"current_mode_update"_s, u"config_option_update"_s,
                                    u"session_info_update"_s, u"usage_update"_s};
    QHash<QString, qsizetype> last;
    QMap<QString, qsizetype> plans;
    for (qsizetype i = 0; i < start; ++i) {
        const QJsonObject update = updateAt(log, i);
        const QString type = update.value(u"sessionUpdate").toString();
        if (latest.contains(type)) {
            last.insert(type, i);
        } else if (type == u"plan"_s || type == u"plan_update"_s) {
            plans.insert(planKey(update), i);
        } else if (type == u"plan_removed"_s) {
            const QString key = planKey(update);
            if (key.isEmpty()) {
                plans.clear();
            } else {
                plans.remove(key);
            }
        }
    }
    QList<qsizetype> out = last.values();
    out.append(plans.values());
    std::sort(out.begin(), out.end());
    return out;
}

// A page's cursor, which the device only echoes back: the log's generation
// (another chat starts a new one) and the entry's place in the whole chat,
// which stays right when a very long chat's oldest entries are dropped.
QString cursorFor(const AgentSession *session, qsizetype index)
{
    return u"%1:%2"_s.arg(session->sessionLogGeneration()).arg(session->sessionLogDropped() + index);
}

// The entry a cursor names in the log now; -1 when it's from another log.
qsizetype indexFor(const AgentSession *session, const QString &cursor, qsizetype size)
{
    const QStringList parts = cursor.split(u':');
    bool generationOk = false;
    bool placeOk = false;
    const int generation = parts.value(0).toInt(&generationOk);
    const qint64 place = parts.value(1).toLongLong(&placeOk);
    if (parts.size() != 2 || !generationOk || !placeOk || generation != session->sessionLogGeneration()) {
        return -1;
    }
    const qint64 index = place - session->sessionLogDropped();
    if (index > size) {
        return -1;
    }
    return qMax<qint64>(0, index); // dropped since: nothing earlier left
}
}

void PhoneHost::sendLogEntry(QWebSocket *socket, const QString &sessionId, QJsonObject params, const QJsonObject &marks)
{
    // A notification of PlasmaLLM's own kept at its place (version 24:
    // blast_radius's card; 30: the agent's suggested switch), only for a
    // device that knows it; marked in its params' _meta.plasmallm.
    if (params.contains(u"method")) {
        const QString method = params.value(u"method").toString();
        const auto client = m_clients.constFind(socket);
        if (client == m_clients.cend() || client->companion < (method == u"_plasmallm/model_switch"_s ? 30 : 24)) {
            return;
        }
        params = params.value(u"params").toObject();
        params.insert(u"sessionId"_s, sessionId);
        if (!marks.isEmpty()) {
            QJsonObject meta = params.value(u"_meta").toObject();
            QJsonObject plasma = meta.value(u"plasmallm").toObject();
            for (auto it = marks.constBegin(); it != marks.constEnd(); ++it) {
                plasma.insert(it.key(), it.value());
            }
            meta.insert(u"plasmallm"_s, plasma);
            params.insert(u"_meta"_s, meta);
        }
        sendNotification(socket, method, params);
        return;
    }
    params.insert(u"sessionId"_s, sessionId);
    if (!marks.isEmpty()) {
        // In the update's _meta.plasmallm, beside `remote` (version 6).
        QJsonObject update = params.value(u"update").toObject();
        QJsonObject meta = update.value(u"_meta").toObject();
        QJsonObject plasma = meta.value(u"plasmallm").toObject();
        for (auto it = marks.constBegin(); it != marks.constEnd(); ++it) {
            plasma.insert(it.key(), it.value());
        }
        meta.insert(u"plasmallm"_s, plasma);
        update.insert(u"_meta"_s, meta);
        params.insert(u"update"_s, update);
    }
    sendNotification(socket, u"session/update"_s, params);
}

QJsonObject PhoneHost::sendHistory(QWebSocket *socket, AgentSession *session, int limit)
{
    const QString sessionId = session->sessionId();
    const QJsonArray log = session->sessionLog();
    QJsonObject meta;
    qsizetype start = 0;
    if (limit > 0) {
        start = pageStart(log, log.size(), limit);
        for (const qsizetype i : stateBefore(log, start)) {
            sendLogEntry(socket, sessionId, log.at(i).toObject(), {});
        }
        const qsizetype earlier = messagesIn(log, 0, start);
        meta.insert(u"earlier"_s, earlier);
        if (earlier > 0) {
            meta.insert(u"before"_s, cursorFor(session, start));
        }
    } else if (limit == 0) {
        // The entire conversation, with its size up front for "340 of 1,200".
        const qsizetype total = messagesIn(log, 0, log.size());
        meta.insert(u"earlier"_s, 0);
        meta.insert(u"total"_s, total);
        if (!log.isEmpty()) {
            sendLogEntry(socket, sessionId, log.at(0).toObject(), {{u"history"_s, QJsonObject{{u"total"_s, total}}}});
            start = 1;
        }
    }
    for (qsizetype i = start; i < log.size(); ++i) {
        sendLogEntry(socket, sessionId, log.at(i).toObject(), {});
    }
    return meta;
}

void PhoneHost::onHistoryRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    const QString sessionId = params.value(u"sessionId").toString();
    // The chat of the tab it follows (version 25), or of the front tab.
    AgentSession *tab = client != m_clients.end() ? tabOf(*client) : nullptr;
    const bool open = tab && !sessionId.isEmpty() && sessionId == tab->sessionId() && sessionId == client->sessionId && !tab->isReplaying();
    const QJsonArray log = open ? tab->sessionLog() : QJsonArray();
    const qsizetype end = open ? indexFor(tab, params.value(u"before").toString(), log.size()) : -1;
    if (end < 0) {
        sendError(socket, id, InvalidParamsCode, u"That chat isn't open here, or it has changed since: open it again."_s, u"not_found"_s,
                  QJsonValue(sessionId));
        return;
    }
    // The page before the cursor, marked as earlier so the device keeps it
    // apart (and never takes a hold from it), then the answer.
    const int limit = client->historyLimit > 0 ? client->historyLimit : DefaultPageMessages;
    const qsizetype start = end > 0 ? pageStart(log, end, limit) : 0;
    for (qsizetype i = start; i < end; ++i) {
        sendLogEntry(socket, sessionId, log.at(i).toObject(), {{u"earlier"_s, true}});
    }
    const qsizetype earlier = messagesIn(log, 0, start);
    QJsonObject result{{u"earlier"_s, earlier}};
    if (earlier > 0) {
        result.insert(u"before"_s, cursorFor(tab, start));
    }
    sendResult(socket, id, result);
}
