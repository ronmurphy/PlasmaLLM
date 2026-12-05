// The agent's suggested switch of model for devices (companion protocol 30,
// TASKLIST item 68, agreed with DroidACP): the card the window shows goes to
// the devices following that chat as _plasmallm/model_switch, on every change
// of its state, and is kept in the chat's history at its place with its latest
// state (AgentSession::publishSwitchCard, PhoneHost::sendLogEntry). A device's
// answer is _plasmallm/model_switch_answer, which does what the window's
// buttons do. The computer never waits on a device.

#include "agentsession.h"
#include "phonehost.h"

#include <QWebSocket>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InvalidParamsCode = -32602;
constexpr int SwitchVersion = 30;
}

void PhoneHost::onSwitchCard(const QJsonObject &params)
{
    const QString sessionId = params.value(u"sessionId").toString();
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        if (it->companion >= SwitchVersion && !it->opening && !sessionId.isEmpty() && it->sessionId == sessionId) {
            sendNotification(it.key(), u"_plasmallm/model_switch"_s, params);
        }
    }
}

void PhoneHost::onSwitchAnswer(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    const QString sessionId = params.value(u"sessionId").toString();
    const QString key = params.value(u"key").toString();
    const QString choice = params.value(u"choice").toString();
    if (sessionId.isEmpty() || key.isEmpty() || !QStringList{u"now"_s, u"later"_s, u"keep"_s}.contains(choice)) {
        sendError(socket, id, InvalidParamsCode, u"model_switch_answer needs a sessionId, a key and a choice: now, later or keep."_s,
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
        const auto client = m_clients.constFind(socket);
        const AgentSession *own = client != m_clients.cend() ? tabOf(*client) : m_session.data();
        sendError(socket, id, InvalidParamsCode, u"That chat isn't open on the computer."_s, u"not_open_chat"_s,
                  own ? QJsonValue(own->sessionId()) : QJsonValue());
        return;
    }
    // Its _plasmallm/model_switch with the new state reaches this device
    // too, before the answer.
    if (!session->answerModelSwitch(key, choice)) {
        sendError(socket, id, InvalidParamsCode, u"That card no longer takes this answer."_s, u"not_pending"_s);
        return;
    }
    sendResult(socket, id, QJsonObject());
}
