// blast_radius's card for devices (companion protocol 24, designed with
// DroidACP): the card the window shows after a turn goes to the devices
// following that chat as _plasmallm/blast, and is kept in the chat's history
// at its place (AgentSession::blastReport, PhoneHost::sendLogEntry). A
// device's "Not a problem" is _plasmallm/blast_not_a_problem, which does what
// the window's button does; any mark, from anywhere, goes to every device
// following a chat in that folder as _plasmallm/blast_marked, so every screen
// agrees.

#include "agentsession.h"
#include "phonehost.h"

#include <QWebSocket>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InvalidParamsCode = -32602;
constexpr int BlastVersion = 24;
}

void PhoneHost::onBlastCard(const QJsonObject &params)
{
    const QString sessionId = params.value(u"sessionId").toString();
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        if (it->companion >= BlastVersion && !it->opening && !sessionId.isEmpty() && it->sessionId == sessionId) {
            sendNotification(it.key(), u"_plasmallm/blast"_s, params);
        }
    }
}

void PhoneHost::onBlastMarked(const QString &folder, const QString &key, bool notAProblem)
{
    // Each device follows a tab's chat (its own from version 25, the front
    // tab's before); it's told when that chat is in this folder.
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        const AgentSession *tab = tabOf(*it);
        if (it->companion < BlastVersion || it->opening || !tab || tab->sessionId().isEmpty() || it->sessionId != tab->sessionId()
            || AgentSession::projectFolder(tab->workingDirectory()) != folder) {
            continue;
        }
        sendNotification(it.key(),
                         u"_plasmallm/blast_marked"_s,
                         QJsonObject{{u"sessionId"_s, tab->sessionId()}, {u"cwd"_s, folder}, {u"key"_s, key}, {u"notAProblem"_s, notAProblem}});
    }
}

void PhoneHost::onBlastRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const QString sessionId = params.value(u"sessionId").toString();
    const QString key = params.value(u"key").toString();
    if (sessionId.isEmpty() || key.isEmpty() || (params.contains(u"notAProblem") && !params.value(u"notAProblem").isBool())) {
        sendError(socket, id, InvalidParamsCode, u"blast_not_a_problem needs a sessionId, a key and (if given) a true or false notAProblem."_s,
                  u"invalid_params"_s);
        return;
    }
    // The chat in front, or another tab's.
    AgentSession *session = m_session && m_session->sessionId() == sessionId ? m_session.data() : nullptr;
    for (const QPointer<AgentSession> &tab : std::as_const(m_tabSessions)) {
        if (!session && tab && tab->sessionId() == sessionId) {
            session = tab.data();
        }
    }
    if (!session) {
        // Naming the chat of the tab it follows.
        const auto client = m_clients.constFind(socket);
        const AgentSession *own = client != m_clients.cend() ? tabOf(*client) : m_session.data();
        sendError(socket, id, InvalidParamsCode, u"That chat isn't open on the computer."_s, u"not_open_chat"_s,
                  own ? QJsonValue(own->sessionId()) : QJsonValue());
        return;
    }
    if (AgentSession::projectFolder(session->workingDirectory()).isEmpty()) {
        sendError(socket, id, InvalidParamsCode, u"That chat has no project folder to keep it for."_s, u"no_folder"_s);
        return;
    }
    // Its _plasmallm/blast_marked reaches this device too, before the answer.
    session->blastNotAProblem(key, params.value(u"notAProblem").toBool(true));
    sendResult(socket, id, QJsonObject());
}
