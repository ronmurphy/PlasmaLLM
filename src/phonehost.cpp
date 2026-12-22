#include "phonehost.h"
#include "appstatus.h"
#include "companionapps.h"
#include "noteboard.h"
#include "pixelpeople.h"
#include "planusage.h"

#include <QCollator>
#include <QDateTime>
#include <QLocale>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>
#include <QWebSocket>
#include <QWebSocketServer>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace
{
constexpr int ParseErrorCode = -32700;
constexpr int MethodNotFoundCode = -32601;
constexpr int InvalidParamsCode = -32602;
constexpr int InternalErrorCode = -32603;

constexpr qint64 IdentityCacheMs = 5 * 60 * 1000;
constexpr int TailscaleTimeoutMs = 10000;
constexpr int RetryMs = 30000;
constexpr int RequestTimeoutMs = 20000; // the request line and headers of a new connection
constexpr int MaxHeaderBytes = 16 * 1024;
constexpr int OpenTimeoutMs = 3 * 60 * 1000; // opening a long chat can take a while
constexpr int CloseElsewhereMs = 10000; // for another Claude to exit when asked to
constexpr int MaxListPages = 50; // pages of the agent's session list looked through for a chat
constexpr qint64 MaxMessageBytes = 64 * 1024 * 1024; // prompts with photos
constexpr int MaxFolders = 500;
// A device's messages wait in its outbox while more than this is still on its
// way, so a ping's pong never waits behind megabytes of history (a 104 MB
// chat looped on the tablet over mobile data, DroidACP found).
constexpr qint64 MaxBytesWaiting = 256 * 1024;

// The companion protocol's version (docs/companion-protocol.md), sent as
// _meta.plasmallm.protocol. It goes up whenever something is added or changed.
constexpr int CompanionProtocolVersion = 36;
// From this version a device follows a tab of its own, whichever is in front
// here (docs/device-own-tab.md); before it, every device follows the front tab.
constexpr int OwnTabVersion = 25;

QStringList tailscaleCommand()
{
    // Tests stand in a fake for tailscale.
    const QStringList custom = QProcess::splitCommand(qEnvironmentVariable("PLASMALLM_TAILSCALE_COMMAND"));
    return custom.isEmpty() ? QStringList{u"tailscale"_s} : custom;
}

QString expandHome(const QString &path)
{
    if (path == u"~"_s || path.startsWith(u"~/"_s)) {
        return QDir::homePath() + path.mid(1);
    }
    return path;
}

QByteArray reasonPhrase(int status)
{
    switch (status) {
    case 200:
        return "OK";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 431:
        return "Request Header Fields Too Large";
    case 503:
        return "Service Unavailable";
    default:
        return "Internal Server Error";
    }
}

QString peerKey(const QHostAddress &address, quint16 port)
{
    return address.toString() + u':' + QString::number(port);
}
}

PhoneHost::PhoneHost(QObject *parent)
    : QObject(parent)
    , m_webSockets(new QWebSocketServer(u"Plasma LLM"_s, QWebSocketServer::NonSecureMode, this))
{
    connect(&m_server, &QTcpServer::pendingConnectionAvailable, this, &PhoneHost::onNewConnection);
    connect(m_webSockets, &QWebSocketServer::newConnection, this, &PhoneHost::onWebSocket);
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setInterval(RetryMs);
    connect(&m_retryTimer, &QTimer::timeout, this, &PhoneHost::restart);
    m_tabsTimer.setSingleShot(true);
    m_tabsTimer.setInterval(0);
    connect(&m_tabsTimer, &QTimer::timeout, this, &PhoneHost::sendState);
    m_activityTimer.setSingleShot(true);
    m_activityTimer.setInterval(1000);
    connect(&m_activityTimer, &QTimer::timeout, this, &PhoneHost::sendState);
    connect(this, &PhoneHost::tabletActivityChanged, this, &PhoneHost::activityChangedSoon);
    connect(this, &PhoneHost::tabletChanged, this, &PhoneHost::updateTabDevices); // which device is the tablet
    // An agent chose its pixel person, or the user let one choose again.
    connect(PixelPeople::notifier(), &PixelPeople::changed, this, [this] {
        m_tabsTimer.start();
    });
    // Version 28: the Claude plan's use, for the device's usage bar.
    connect(PlanUsage::instance(), &PlanUsage::changed, this, [this] {
        m_tabsTimer.start();
    });
    // Version 34: an app turned off or forgotten in Settings.
    connect(CompanionApps::instance(), &CompanionApps::appTurnedOff, this, &PhoneHost::onAppTurnedOff);
}

void PhoneHost::activityChangedSoon()
{
    // Throttled, not debounced: a steady stream still gets one state a second.
    if (!m_activityTimer.isActive()) {
        m_activityTimer.start();
    }
}

QList<QObject *> PhoneHost::tabSessions() const
{
    QList<QObject *> sessions;
    for (const QPointer<AgentSession> &session : m_tabSessions) {
        if (session) {
            sessions.append(session.data());
        }
    }
    return sessions;
}

void PhoneHost::setTabSessions(const QList<QObject *> &sessions)
{
    QList<QPointer<AgentSession>> tabs;
    for (QObject *object : sessions) {
        if (auto *session = qobject_cast<AgentSession *>(object)) {
            tabs.append(session);
        }
    }
    if (tabs == m_tabSessions) {
        return;
    }
    m_tabSessions = tabs;
    watchSessions();
    m_tabsTimer.start();
    Q_EMIT tabSessionsChanged();
}

void PhoneHost::watchSessions()
{
    QList<AgentSession *> wanted;
    for (const QPointer<AgentSession> &session : std::as_const(m_tabSessions)) {
        if (session && !wanted.contains(session.data())) {
            wanted.append(session.data());
        }
    }
    if (m_session && !wanted.contains(m_session.data())) {
        wanted.append(m_session.data()); // the one chat, without tabs
    }
    const QList<AgentSession *> watched = m_watches.keys();
    for (AgentSession *session : watched) {
        if (!wanted.contains(session)) {
            unwatch(session);
        }
    }
    for (AgentSession *session : std::as_const(wanted)) {
        if (!m_watches.contains(session)) {
            watch(session);
        }
    }
}

void PhoneHost::watch(AgentSession *session)
{
    auto watch = std::make_shared<TabWatch>();
    watch->tabId = session->tabId();
    watch->sessionId = session->sessionId();
    watch->receiver = std::make_unique<QObject>();
    QObject *receiver = watch->receiver.get();
    TabWatch *its = watch.get(); // lives as long as its receiver
    its->configTimer = new QTimer(receiver);
    its->configTimer->setSingleShot(true);
    its->configTimer->setInterval(300);
    connect(its->configTimer, &QTimer::timeout, receiver, [this, session] {
        sendConfigOptions(session);
    });
    // What the devices following it have already, from opening its chat.
    its->lastModeId = session->currentModeId();
    its->lastConfigOptions = session->sessionSetupJson().value(u"configOptions").toArray();
    if (session->status() == AgentSession::Prompting) {
        its->turnSessionId = session->sessionId();
    }
    its->agentWasRunning = session->isRunning();
    its->agentWasReady = session->isInitialized() && !session->sessionId().isEmpty();

    connect(session, &AgentSession::agentUpdate, receiver, [this, session](const QJsonObject &params) {
        onAgentUpdate(session, params);
    });
    connect(session, &AgentSession::blastCardAdded, receiver, [this](const QJsonObject &params) {
        onBlastCard(params);
    });
    connect(session, &AgentSession::switchCardChanged, receiver, [this](const QJsonObject &params) {
        onSwitchCard(params);
    });
    // Emitted once, by the tab where the mark was made, for every tab on that folder.
    connect(session, &AgentSession::blastMarked, receiver, [this](const QString &folder, const QString &key, bool notAProblem) {
        onBlastMarked(folder, key, notAProblem);
    });
    connect(session, &AgentSession::promptSent, receiver, [this, session](const QJsonArray &blocks, const QString &messageId) {
        onPromptSent(session, blocks, messageId);
    });
    // A turn from the Claude app (Remote Control) or Claude's own opens like a prompt's.
    connect(session, &AgentSession::remoteTurnStarted, receiver, [this, session] {
        onPromptSent(session, {}, {});
    });
    connect(session, &AgentSession::permissionAsked, receiver, [this, session](const QString &key, const QJsonObject &params) {
        onPermissionAsked(session, key, params);
    });
    connect(session, &AgentSession::permissionSettled, receiver, [this, session](const QString &key) {
        onPermissionSettled(session, key);
    });
    connect(session, &AgentSession::turnFinished, receiver, [this, session](const QString &stopReason) {
        onTurnFinished(session, stopReason);
    });
    connect(session, &AgentSession::chatReady, receiver, [this, session] {
        finishOpening(session);
        sendState();
    });
    for (const auto signal : {&AgentSession::statusChanged, &AgentSession::agentInfoChanged}) {
        connect(session, signal, receiver, [this, session] {
            onSessionStatus(session);
        });
    }
    connect(session, &AgentSession::sessionChanged, receiver, [this, session] {
        onChatChanged(session);
    });
    connect(session, &AgentSession::workingDirectoryChanged, receiver, [this] {
        sendState();
    });
    connect(session, &AgentSession::modesChanged, receiver, [this, session] {
        onModesChanged(session);
    });
    // The pixel people (version 9).
    for (const auto signal : {&AgentSession::activityChanged, &AgentSession::usageChanged}) {
        connect(session, signal, receiver, [this] {
            activityChangedSoon();
        });
    }
    // Version 26: its prompt cache, read after each of its requests.
    connect(session, &AgentSession::promptCacheChanged, receiver, [this] {
        m_tabsTimer.start();
    });
    connect(session, &AgentSession::configOptionsChanged, receiver, [this, its] {
        m_tabsTimer.start();
        its->configTimer->start();
    });
    connect(session, &AgentSession::onBreakChanged, receiver, [this] {
        m_tabsTimer.start();
    });
    followTabletTurns(session, receiver);
    // A tab the window destroys before telling (or the one chat, without tabs).
    watch->destroyedConnection = connect(session, &QObject::destroyed, this, [this, session] {
        unwatch(session);
    });
    m_watches.insert(session, watch);
}

void PhoneHost::unwatch(AgentSession *session)
{
    // `session` may be half destroyed: only its watch is read here.
    const std::shared_ptr<TabWatch> watch = m_watches.value(session);
    if (!watch) {
        return;
    }
    QObject::disconnect(watch->destroyedConnection);
    // Its approvals are gone with it, on every device.
    for (auto it = watch->permissionTools.cbegin(); it != watch->permissionTools.cend(); ++it) {
        settlePermission(watch->tabId, it.key(), it.value(), watch->sessionId);
        m_tabletPermissions.remove(permissionId(watch->tabId, it.key()));
    }
    watch->permissionTools.clear();
    // The devices following it (version 25) follow the front tab now: a
    // request waiting there fails, a prompt there ends, without stillRunning.
    const QList<QWebSocket *> sockets = m_clients.keys();
    for (QWebSocket *socket : sockets) {
        const auto client = m_clients.find(socket);
        if (client == m_clients.end() || client->tab != session) {
            continue;
        }
        if (client->companion < OwnTabVersion) {
            client->tab = nullptr;
            continue;
        }
        if (client->opening) {
            client->opening = false;
            const QString tabId = std::exchange(client->openTabId, {});
            sendError(socket, client->openId, InternalErrorCode, u"The tab closed on the computer."_s, u"open_failed"_s,
                      QJsonValue(QJsonValue::Undefined), tabId.isEmpty() ? QJsonObject() : QJsonObject{{u"tabId"_s, tabId}});
        }
        follow(socket, m_session != session ? m_session.data() : nullptr, true);
    }
    // A turn running there ends for everyone who heard it start.
    if (!watch->turnSessionId.isEmpty()) {
        const QJsonObject ended{{u"sessionId"_s, watch->turnSessionId}, {u"tabId"_s, watch->tabId}, {u"state"_s, u"ended"_s},
                                {u"stopReason"_s, u"cancelled"_s}};
        for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
            if (it->initialized && it->companion >= OwnTabVersion) {
                sendNotification(it.key(), u"_plasmallm/turn"_s, ended);
            }
        }
    }
    m_watches.remove(session);
    sendNextTabletCall();
    m_tabsTimer.start();
}

PhoneHost::TabWatch *PhoneHost::watchOf(const AgentSession *session) const
{
    const auto it = m_watches.constFind(const_cast<AgentSession *>(session));
    return it == m_watches.cend() ? nullptr : it->get();
}

AgentSession *PhoneHost::watchedTab(const QString &tabId) const
{
    for (auto it = m_watches.cbegin(); it != m_watches.cend(); ++it) {
        if (it.value()->tabId == tabId) {
            return it.key();
        }
    }
    return nullptr;
}

QString PhoneHost::permissionId(const QString &tabId, const QString &key)
{
    return tabId + u'/' + key;
}

AgentSession *PhoneHost::tabOf(const Client &client) const
{
    if (client.companion >= OwnTabVersion && client.tab && m_watches.contains(client.tab)) {
        return client.tab;
    }
    return m_session;
}

int PhoneHost::followers(const AgentSession *tab) const
{
    int count = 0;
    for (const Client &client : m_clients) {
        if (client.initialized && tabOf(client) == tab) {
            ++count;
        }
    }
    return count;
}

void PhoneHost::follow(QWebSocket *socket, AgentSession *tab, bool closed)
{
    const auto client = m_clients.find(socket);
    if (client == m_clients.end()) {
        return;
    }
    AgentSession *left = closed ? client->tab : tabOf(*client);
    if (left == tab) {
        client->tab = tab;
        return;
    }
    const TabWatch *watch = m_watches.value(left).get();
    // Its prompt there ends for it; the turn goes on there unless the tab closed.
    if (!client->promptId.isNull() && !client->promptId.isUndefined()) {
        QJsonObject cancelled{{u"stopReason"_s, u"cancelled"_s}};
        if (!closed) {
            cancelled.insert(u"_meta"_s, QJsonObject{{u"plasmallm"_s, QJsonObject{{u"stillRunning"_s, true}}}});
        }
        sendResult(socket, client->promptId, cancelled);
        client->promptId = QJsonValue();
    }
    if (watch) {
        // A turn it was watching ends for it (unwatch tells everyone when the tab closed).
        if (!closed && !watch->turnSessionId.isEmpty() && client->sessionId == watch->turnSessionId) {
            sendNotification(socket,
                             u"_plasmallm/turn"_s,
                             QJsonObject{{u"sessionId"_s, watch->turnSessionId}, {u"tabId"_s, watch->tabId}, {u"state"_s, u"ended"_s},
                                         {u"stopReason"_s, u"cancelled"_s}, {u"stillRunning"_s, true}});
        }
        // Its approvals there aren't its to answer any more. The tablet keeps
        // hearing about tablet actions, whatever it follows.
        const bool tablet = socket == m_tablet.socket.data();
        for (auto it = watch->permissionTools.cbegin(); it != watch->permissionTools.cend(); ++it) {
            if (!(tablet && client->toldElsewhere.contains(permissionId(watch->tabId, it.key())))) {
                settlePermission(watch->tabId, it.key(), it.value(), watch->sessionId, socket);
            }
        }
    }
    const auto again = m_clients.find(socket);
    if (again == m_clients.end()) {
        return;
    }
    again->tab = tab;
    // A device starting to follow a tab brings its person back from the
    // break room, as bringing a tab to the front does.
    if (tab && !closed) {
        tab->setOnBreak(false);
    }
    m_tabsTimer.start(); // the tabs' `devices` changed
}

AgentCatalog *PhoneHost::catalog() const
{
    return m_catalog;
}

void PhoneHost::setCatalog(AgentCatalog *catalog)
{
    if (catalog == m_catalog) {
        return;
    }
    m_catalog = catalog;
    Q_EMIT catalogChanged();
}

PhoneHost::~PhoneHost()
{
    ++m_generation;
    // The tabs may outlive phone access.
    for (const std::shared_ptr<TabWatch> &watch : std::as_const(m_watches)) {
        QObject::disconnect(watch->destroyedConnection);
    }
    m_watches.clear();
    m_server.close();
    const QList<QWebSocket *> sockets = m_clients.keys();
    m_clients.clear();
    for (QWebSocket *socket : sockets) {
        socket->disconnect(this);
        socket->abort();
    }
}

void PhoneHost::setSession(AgentSession *session)
{
    if (session == m_session) {
        return;
    }
    // Another of the window's tabs coming to the front is, to the devices
    // following the front tab (before version 25), the computer leaving one
    // chat for another (docs/companion-protocol.md). Its turn goes on there.
    const bool switching = m_session && session;
    if (switching) {
        leaveFront(m_session, m_session->status() == AgentSession::Prompting);
    }
    m_session = session;
    watchSessions(); // every tab's chat is watched, the front tab's too
    if (switching) {
        updateTabletActivity(); // the strip shows this tab's count
        sendState(); // the new chat's, for older devices; `front` for the others
    }
    Q_EMIT sessionChanged();
}

void PhoneHost::leaveFront(AgentSession *left, bool stillRunning)
{
    const auto older = [](const Client &client) {
        return client.companion < OwnTabVersion;
    };
    failOpening(left, u"Plasma LLM switched to another tab."_s, u"open_failed"_s, true);
    const TabWatch *watch = watchOf(left);
    QJsonObject cancelled{{u"stopReason"_s, u"cancelled"_s}};
    if (stillRunning) {
        cancelled.insert(u"_meta"_s, QJsonObject{{u"plasmallm"_s, QJsonObject{{u"stillRunning"_s, true}}}});
    }
    const QList<QWebSocket *> sockets = m_clients.keys();
    for (QWebSocket *socket : sockets) {
        auto client = m_clients.find(socket);
        if (client == m_clients.end() || !older(*client)) {
            continue;
        }
        // Its approvals are the front tab's from now on.
        if (watch) {
            for (auto it = watch->permissionTools.cbegin(); it != watch->permissionTools.cend(); ++it) {
                settlePermission(watch->tabId, it.key(), it.value(), watch->sessionId, socket);
            }
        }
        client = m_clients.find(socket);
        if (client != m_clients.end() && !client->promptId.isNull() && !client->promptId.isUndefined()) {
            sendResult(socket, client->promptId, cancelled);
            client->promptId = QJsonValue();
        }
    }
    // The turn ends for them; its real end goes to devices on version 25 only.
    if (watch && !watch->turnSessionId.isEmpty()) {
        QJsonObject ended{{u"sessionId"_s, watch->turnSessionId}, {u"state"_s, u"ended"_s}, {u"stopReason"_s, u"cancelled"_s}};
        if (stillRunning) {
            ended.insert(u"stillRunning"_s, true);
        }
        for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
            if (it->initialized && older(*it)) {
                sendNotification(it.key(), u"_plasmallm/turn"_s, ended);
            }
        }
    }
}

void PhoneHost::setEnabled(bool enabled)
{
    if (enabled == m_enabled) {
        return;
    }
    m_enabled = enabled;
    Q_EMIT enabledChanged();
    updateTabletServer();
    restart();
}

void PhoneHost::setPort(int port)
{
    if (port == m_port || port <= 0 || port > 65535) {
        return;
    }
    m_port = port;
    Q_EMIT portChanged();
    if (m_enabled) {
        restart();
    }
}

QStringList PhoneHost::devices() const
{
    QStringList names;
    for (const Client &client : m_clients) {
        if (!names.contains(client.device)) {
            names.append(client.device);
        }
    }
    names.sort(Qt::CaseInsensitive);
    return names;
}

int PhoneHost::protocolVersion()
{
    return CompanionProtocolVersion;
}

QString PhoneHost::describeDevices() const
{
    const auto clock = [](const QDateTime &when) {
        return QLocale().toString(when.time(), QLocale::ShortFormat);
    };
    QStringList lines;
    if (!m_enabled) {
        lines.append(u"Phone access is off (Plasma LLM's settings)."_s);
    } else {
        lines.append(u"Phone access: %1; companion protocol %2."_s.arg(m_status).arg(CompanionProtocolVersion));
    }
    if (m_clients.isEmpty()) {
        lines.append(u"No devices are connected."_s);
    } else {
        lines.append(u"Connected:"_s);
        for (const Client &client : m_clients) {
            QString line = u"- %1: %2, %3, connected at %4"_s.arg(client.device,
                                                                   client.app.isEmpty() ? u"an app that didn't say its name"_s : client.app,
                                                                   client.companion > 0 ? u"companion protocol %1"_s.arg(client.companion)
                                                                                        : u"a plain ACP client"_s,
                                                                   clock(client.connectedAt));
            const AgentSession *tab = tabOf(client);
            if (client.sessionId.isEmpty()) {
                line += u", no chat open"_s;
            } else if (tab && client.sessionId == tab->sessionId()) {
                // Version 25: a device may show a tab in the back.
                const QString which = tab == m_session ? u"the chat in front here"_s
                                                       : u"the chat of the %1 tab, in the back"_s.arg(QFileInfo(tab->currentCwd()).fileName());
                line += tab->shownTitle().isEmpty() ? u", shows %1"_s.arg(which) : u", shows %1 (“%2”)"_s.arg(which, tab->shownTitle());
            } else {
                line += u", shows chat %1"_s.arg(client.sessionId);
            }
            lines.append(line);
        }
    }
    if (!m_departures.isEmpty()) {
        lines.append(u"Latest to leave:"_s);
        for (const Departure &left : m_departures) {
            lines.append(u"- %1 at %2: %3"_s.arg(left.device, clock(left.at), left.why));
        }
    }
    if (!tabletName().isEmpty()) {
        lines.append(u"Tablet offered for the tablet tools: %1."_s.arg(tabletName()));
    }
    return lines.join(u'\n');
}

void PhoneHost::setStatus(const QString &status)
{
    if (status == m_status) {
        return;
    }
    m_status = status;
    Q_EMIT statusChanged();
}

void PhoneHost::note(const QString &line, AgentSession *session)
{
    if (AgentSession *where = session ? session : m_session.data()) {
        where->logNote(u"Phone access: "_s + line);
    }
}

// ---------------------------------------------------------------- listening

void PhoneHost::stop(const QString &status)
{
    m_retryTimer.stop();
    const bool wasListening = m_server.isListening();
    m_server.close();
    m_upgrading.clear();
    const QList<QWebSocket *> sockets = m_clients.keys();
    for (QWebSocket *socket : sockets) {
        socket->close(QWebSocketProtocol::CloseCodeGoingAway, u"Phone access was turned off in Plasma LLM"_s);
    }
    setStatus(status);
    if (wasListening) {
        note(u"stopped listening"_s);
        Q_EMIT statusChanged(); // listening changed
    }
}

void PhoneHost::restart()
{
    const int generation = ++m_generation;
    if (!m_enabled) {
        stop(u"Off"_s);
        return;
    }
    stop(u"Starting…"_s);
    runTailscale({u"ip"_s, u"-4"_s}, [this, generation](bool ok, bool, const QByteArray &out) {
        if (generation != m_generation) {
            return;
        }
        const QString address = QString::fromUtf8(out).section(u'\n', 0, 0).trimmed();
        QHostAddress host;
        if (!ok || !host.setAddress(address)) {
            setStatus(u"Tailscale isn't running or signed in on this computer (trying again every %1 s)"_s.arg(RetryMs / 1000));
            m_retryTimer.start();
            return;
        }
        whois(address, [this, generation, address, host](const Identity &self) {
            if (generation != m_generation) {
                return;
            }
            if (!self.answered) {
                setStatus(u"Tailscale didn't answer (trying again every %1 s)"_s.arg(RetryMs / 1000));
                m_retryTimer.start();
                return;
            }
            if (self.login.isEmpty()) {
                // A tagged device has no owner to compare with.
                setStatus(u"Tailscale can't say whose this computer is (a tagged device?); phone access needs it signed in to your account"_s);
                m_retryTimer.start();
                return;
            }
            m_self = self;
            m_address = address;
            if (!m_server.listen(host, quint16(m_port))) {
                setStatus(u"Can't listen on port %1: %2 (trying again every %3 s)"_s.arg(m_port).arg(m_server.errorString()).arg(RetryMs / 1000));
                m_retryTimer.start();
                return;
            }
            setStatus(u"Listening on %1:%2 (Tailscale, your devices only)"_s.arg(self.device).arg(m_port));
            note(u"listening on %1:%2 (%3)"_s.arg(self.device).arg(m_port).arg(address));
        });
    });
}

void PhoneHost::runTailscale(const QStringList &args, std::function<void(bool, bool, const QByteArray &)> done)
{
    QStringList command = tailscaleCommand();
    auto *process = new QProcess(this);
    process->setProgram(command.takeFirst());
    process->setArguments(command + args);
    auto finished = std::make_shared<bool>(false);
    const QPointer<PhoneHost> self(this);
    auto finish = [self, process, done, finished](bool ok, bool answered) {
        if (*finished) {
            return;
        }
        *finished = true;
        const QByteArray out = ok ? process->readAllStandardOutput() : QByteArray();
        process->deleteLater();
        if (self) {
            done(ok, answered, out);
        }
    };
    connect(process, &QProcess::finished, process, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit && code == 0, status == QProcess::NormalExit);
    });
    connect(process, &QProcess::errorOccurred, process, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(false, false);
        }
    });
    QTimer::singleShot(TailscaleTimeoutMs, process, [process, finish] {
        // After the window was busy for longer than this, the timer can come
        // before the news that tailscale finished in time: look first, or a
        // phone of the user's was refused as a stranger.
        if (process->state() == QProcess::NotRunning || process->waitForFinished(0)) {
            return;
        }
        process->kill();
        process->waitForFinished(500);
        finish(false, false);
    });
    process->start();
}

void PhoneHost::whois(const QString &address, std::function<void(const Identity &)> done)
{
    const auto cached = m_identities.constFind(address);
    if (cached != m_identities.cend() && QDateTime::currentMSecsSinceEpoch() - cached->checkedAt < IdentityCacheMs) {
        done(*cached);
        return;
    }
    runTailscale({u"whois"_s, u"--json"_s, address}, [this, address, done](bool ok, bool answered, const QByteArray &out) {
        Identity who;
        who.checkedAt = QDateTime::currentMSecsSinceEpoch();
        who.answered = answered; // "no match" is an answer: a stranger
        const QJsonObject answer = ok ? QJsonDocument::fromJson(out).object() : QJsonObject();
        const QJsonObject node = answer.value(u"Node").toObject();
        // A tagged device belongs to the tailnet, not to a person: never "yours".
        if (node.value(u"Tags").toArray().isEmpty()) {
            who.login = answer.value(u"UserProfile").toObject().value(u"LoginName").toString();
        }
        who.device = node.value(u"ComputedName").toString();
        if (who.device.isEmpty()) {
            who.device = node.value(u"Hostinfo").toObject().value(u"Hostname").toString();
        }
        if (who.device.isEmpty()) {
            who.device = node.value(u"Name").toString().section(u'.', 0, 0);
        }
        if (who.device.isEmpty()) {
            who.device = address;
        }
        if (!who.login.isEmpty()) {
            m_identities.insert(address, who);
        }
        done(who);
    });
}

// ---------------------------------------------------------------- connections

void PhoneHost::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        const QPointer<QTcpSocket> guard(socket);
        bool mapped = false;
        const quint32 ipv4 = socket->peerAddress().toIPv4Address(&mapped);
        const QString address = mapped ? QHostAddress(ipv4).toString() : socket->peerAddress().toString();
        // Until it is routed, a connection that goes away is just dropped.
        auto dropped = std::make_shared<QMetaObject::Connection>(connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater));
        QTimer::singleShot(RequestTimeoutMs, socket, [guard] {
            if (guard && !guard->property("plasmallmRouted").toBool()) {
                guard->abort();
            }
        });
        whois(address, [this, guard, address, dropped](const Identity &who) {
            if (!guard) {
                return;
            }
            if (!who.answered) {
                // Not a stranger, just not checked: the device tries again.
                note(u"couldn't check %1: Tailscale didn't answer in time"_s.arg(address));
                replyHttp(guard, 503, QJsonObject{{u"error"_s, u"Plasma LLM couldn't check this device with Tailscale just now. Try again."_s}});
                return;
            }
            if (who.login.isEmpty() || who.login != m_self.login) {
                note(u"refused %1 (%2): %3"_s.arg(who.device,
                                                  address,
                                                  who.login.isEmpty() ? u"Tailscale doesn't know it as a person's device"_s
                                                                      : u"signed in to another Tailscale account"_s));
                replyHttp(guard, 403, QJsonObject{{u"error"_s, u"Plasma LLM only lets in devices signed in to the same Tailscale account."_s}});
                return;
            }
            QObject::disconnect(*dropped);
            routeConnection(guard, who);
        });
    }
}

void PhoneHost::routeConnection(QTcpSocket *socket, const Identity &identity)
{
    auto readConnection = std::make_shared<QMetaObject::Connection>();
    auto route = [this, socket, identity, readConnection] {
        const QByteArray head = socket->peek(MaxHeaderBytes + 4);
        const qsizetype end = head.indexOf("\r\n\r\n");
        if (end < 0 && head.size() <= MaxHeaderBytes) {
            return; // the rest of the request is still on its way
        }
        QObject::disconnect(*readConnection);
        socket->setProperty("plasmallmRouted", true);
        if (end < 0) {
            replyHttp(socket, 431, QJsonObject{{u"error"_s, u"The request is too large."_s}});
            return;
        }
        const QList<QByteArray> lines = head.left(end).split('\n');
        const QList<QByteArray> requestLine = lines.value(0).trimmed().split(' ');
        bool upgrade = false;
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i);
            const qsizetype colon = line.indexOf(':');
            if (colon > 0 && line.left(colon).trimmed().toLower() == "upgrade" && line.mid(colon + 1).trimmed().toLower() == "websocket") {
                upgrade = true;
            }
        }
        if (upgrade) {
            m_upgrading.insert(peerKey(socket->peerAddress(), socket->peerPort()), identity);
            // The WebSocket owns the connection from here on.
            socket->disconnect(this);
            QObject::disconnect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            m_webSockets->handleConnection(socket);
            return;
        }
        const QUrl url(u"http://phone"_s + QString::fromUtf8(requestLine.value(1)));
        const QString path = url.path();
        if (requestLine.value(0) != "GET") {
            replyHttp(socket, 404, QJsonObject{{u"error"_s, u"Not found"_s}});
        } else if (path == u"/droidacp/folders"_s) {
            replyFolders(socket, QUrlQuery(url).queryItemValue(u"path"_s, QUrl::FullyDecoded));
        } else if (path == u"/"_s) {
            replyHttp(socket,
                      200,
                      QJsonObject{{u"name"_s, u"Plasma LLM"_s},
                                  {u"message"_s, u"Phone access is on. Connect to this address with DroidACP (or another WebSocket ACP client)."_s}});
        } else {
            replyHttp(socket, 404, QJsonObject{{u"error"_s, u"Not found"_s}});
        }
    };
    *readConnection = connect(socket, &QTcpSocket::readyRead, this, route);
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    route();
}

void PhoneHost::replyHttp(QTcpSocket *socket, int status, const QJsonObject &body)
{
    if (!socket) {
        return;
    }
    socket->setProperty("plasmallmRouted", true);
    const QByteArray content = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QByteArray reply = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reasonPhrase(status) + "\r\n";
    reply += "Content-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\n";
    reply += "Content-Length: " + QByteArray::number(content.size()) + "\r\nConnection: close\r\n\r\n";
    socket->write(reply + content);
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater, Qt::UniqueConnection);
    socket->disconnectFromHost(); // once everything is written
    if (socket->state() == QAbstractSocket::UnconnectedState) {
        socket->deleteLater();
    }
}

void PhoneHost::replyFolders(QTcpSocket *socket, const QString &requested)
{
    // Like acp-bridge.js: folder names only (no hidden ones), for DroidACP's
    // folder picker.
    QString path = expandHome(requested.trimmed());
    path = path.isEmpty() ? QDir::homePath() : QDir::cleanPath(QDir::home().absoluteFilePath(path));
    const QFileInfo info(path);
    if (!info.isDir()) {
        replyHttp(socket, 404, QJsonObject{{u"error"_s, QString(u"No such folder: "_s + path)}, {u"path"_s, path}});
        return;
    }
    if (!info.isReadable() || !info.isExecutable()) {
        replyHttp(socket, 403, QJsonObject{{u"error"_s, QString(u"Not allowed to open "_s + path)}, {u"path"_s, path}});
        return;
    }
    QStringList folders = QDir(path).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(folders.begin(), folders.end(), [&collator](const QString &a, const QString &b) {
        return collator.compare(a, b) < 0;
    });
    const bool truncated = folders.size() > MaxFolders;
    QDir parent(path);
    const QJsonValue parentPath = parent.cdUp() ? QJsonValue(parent.absolutePath()) : QJsonValue(QJsonValue::Null);
    replyHttp(socket,
              200,
              QJsonObject{
                  {u"path"_s, path},
                  {u"parent"_s, parentPath},
                  {u"home"_s, QDir::homePath()},
                  {u"cwd"_s, m_session ? m_session->currentCwd() : QDir::homePath()},
                  {u"separator"_s, u"/"_s},
                  {u"folders"_s, QJsonArray::fromStringList(folders.mid(0, MaxFolders))},
                  {u"truncated"_s, truncated},
              });
}

void PhoneHost::onWebSocket()
{
    while (QWebSocket *socket = m_webSockets->nextPendingConnection()) {
        const QString key = peerKey(socket->peerAddress(), socket->peerPort());
        if (!m_upgrading.contains(key)) {
            socket->abort(); // not one that passed the Tailscale check
            socket->deleteLater();
            continue;
        }
        const Identity who = m_upgrading.take(key);
        socket->setParent(this);
        socket->setMaxAllowedIncomingMessageSize(MaxMessageBytes);
        socket->setMaxAllowedIncomingFrameSize(MaxMessageBytes);
        Client client;
        client.device = who.device;
        client.connectedAt = QDateTime::currentDateTime();
        m_clients.insert(socket, client);
        connect(socket, &QWebSocket::textMessageReceived, this, [this, socket](const QString &text) {
            onMessage(socket, text);
        });
        connect(socket, &QWebSocket::bytesWritten, this, [this, socket] {
            pumpOutbox(socket);
        });
        connect(socket, &QWebSocket::disconnected, this, [this, socket] {
            const auto it = m_clients.constFind(socket);
            if (it != m_clients.cend()) {
                note(u"%1 disconnected"_s.arg(it->device));
                const QString device = it->device;
                const QString reason = socket->closeReason();
                const int code = int(socket->closeCode());
                m_departures.append({device, QDateTime::currentDateTime(),
                                     !reason.isEmpty() ? reason
                                         : code == QWebSocketProtocol::CloseCodeNormal || code == QWebSocketProtocol::CloseCodeGoingAway
                                         ? u"it closed the connection"_s
                                         : u"the connection was lost (code %1)"_s.arg(code)});
                while (m_departures.size() > 5) {
                    m_departures.removeFirst();
                }
                tabletGone(socket);
                appsGone(socket);
                const bool readTodo = !it->todoFolders.isEmpty();
                m_clients.erase(it);
                if (readTodo) {
                    watchTodoFolders(); // only the lists still read
                }
                m_tabsTimer.start(); // the tabs' `devices` (version 25)
                Q_EMIT devicesChanged();
                Q_EMIT deviceLeft(device);
            }
            socket->deleteLater();
        });
        note(u"%1 connected"_s.arg(who.device));
        Q_EMIT devicesChanged();
        Q_EMIT deviceConnected(who.device);
    }
}

// ---------------------------------------------------------------- ACP towards the phone

void PhoneHost::sendJson(QWebSocket *socket, const QJsonObject &message)
{
    if (!socket || !socket->isValid()) {
        return;
    }
    // One queue per device keeps everything in order: history, live updates,
    // approvals, state. The next goes once the socket has caught up.
    const auto client = m_clients.find(socket);
    if (client != m_clients.end() && (!client->outbox.isEmpty() || socket->bytesToWrite() > MaxBytesWaiting)) {
        client->outbox.enqueue(message);
        return;
    }
    socket->sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void PhoneHost::pumpOutbox(QWebSocket *socket)
{
    const auto client = m_clients.find(socket);
    if (client == m_clients.end()) {
        return;
    }
    while (!client->outbox.isEmpty() && socket->isValid() && socket->bytesToWrite() <= MaxBytesWaiting) {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(client->outbox.dequeue()).toJson(QJsonDocument::Compact)));
    }
}

void PhoneHost::sendResult(QWebSocket *socket, const QJsonValue &id, const QJsonValue &result)
{
    sendJson(socket, QJsonObject{{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, id}, {u"result"_s, result}});
}

void PhoneHost::sendError(QWebSocket *socket,
                          const QJsonValue &id,
                          int code,
                          const QString &message,
                          const QString &reason,
                          const QJsonValue &sessionId,
                          const QJsonObject &extra)
{
    QJsonObject error{{u"code"_s, code}, {u"message"_s, message}};
    if (!reason.isEmpty()) {
        QJsonObject plasma = extra;
        plasma.insert(u"reason"_s, reason);
        if (!sessionId.isUndefined()) {
            plasma.insert(u"sessionId"_s, sessionId);
        }
        error.insert(u"data"_s, QJsonObject{{u"plasmallm"_s, plasma}});
    }
    sendJson(socket, QJsonObject{{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, id}, {u"error"_s, error}});
}

void PhoneHost::sendNotification(QWebSocket *socket, const QString &method, const QJsonObject &params)
{
    sendJson(socket, QJsonObject{{u"jsonrpc"_s, u"2.0"_s}, {u"method"_s, method}, {u"params"_s, params}});
}

QList<QWebSocket *> PhoneHost::viewers(const AgentSession *session) const
{
    QList<QWebSocket *> out;
    const QString sessionId = session ? session->sessionId() : QString();
    if (sessionId.isEmpty()) {
        return out;
    }
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        if (!it->opening && it->sessionId == sessionId && tabOf(*it) == session) {
            out.append(it.key());
        }
    }
    return out;
}

void PhoneHost::onMessage(QWebSocket *socket, const QString &text)
{
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8());
    if (!document.isObject()) {
        sendError(socket, QJsonValue::Null, ParseErrorCode, u"Not a JSON-RPC message"_s);
        return;
    }
    const QJsonObject message = document.object();
    const QString method = message.value(u"method").toString();
    const QJsonObject params = message.value(u"params").toObject();
    if (!method.isEmpty()) {
        if (message.contains(u"id"_s)) {
            onRequest(socket, message.value(u"id"), method, params);
        } else if (method == u"session/cancel"_s) {
            stopTurn(socket, params.value(u"sessionId").toString());
        } else if (method == u"mcp/message"_s) {
            onAppNotification(socket, params); // version 34: an app's MCP notification
        }
        return;
    }
    if (onTabletAnswer(socket, message) || onAppAnswer(socket, message)) {
        return;
    }
    // An answer to a permission request we passed on.
    const auto client = m_clients.find(socket);
    if (client == m_clients.end()) {
        return;
    }
    // To the tab that asked, which may be in the back now.
    const PermissionRef asked = client->permissionRequests.take(message.value(u"id").toInt());
    const QJsonObject outcome = message.value(u"result").toObject().value(u"outcome").toObject();
    AgentSession *tab = asked.key.isEmpty() ? nullptr : watchedTab(asked.tabId);
    if (tab && outcome.value(u"outcome").toString() == u"selected"_s) {
        note(u"%1 answered a permission request"_s.arg(client->device), tab);
        tab->respondPermission(asked.key, outcome.value(u"optionId").toString());
    }
}

QJsonObject PhoneHost::initializeResult(const Client &client) const
{
    QJsonObject result = m_session->agentInitializeResult();
    // Signing in to the agent happens in Plasma LLM, not on the phone.
    result.insert(u"authMethods"_s, QJsonArray());
    if (client.companion >= 2) {
        // It may offer a tablet's tools ("MCP over ACP"), whatever the setting says.
        QJsonObject capabilities = result.value(u"agentCapabilities").toObject();
        QJsonObject mcp = capabilities.value(u"mcpCapabilities").toObject();
        mcp.insert(u"acp"_s, true);
        capabilities.insert(u"mcpCapabilities"_s, mcp);
        result.insert(u"agentCapabilities"_s, capabilities);
    }
    QJsonObject meta = result.value(u"_meta").toObject();
    // Version 25: its own state, whose tabId is the front tab, which it
    // follows until it opens a chat.
    QJsonObject plasma = stateJson(client);
    plasma.insert(u"version"_s, AppStatus::version());
    plasma.insert(u"protocol"_s, CompanionProtocolVersion);
    meta.insert(u"plasmallm"_s, plasma);
    result.insert(u"_meta"_s, meta);
    return result;
}

void PhoneHost::onRequest(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    if (client == m_clients.end()) {
        return;
    }
    if (!m_session) {
        sendError(socket, id, InternalErrorCode, u"Plasma LLM has no agent session."_s, u"agent_not_running"_s);
        return;
    }
    const QPointer<QWebSocket> guard(socket);

    if (method == u"initialize"_s) {
        // A companion says so, and which protocol it speaks; then "new chat"
        // always means a new one (see openChat).
        client->companion = qMax(0, params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"protocol").toInt());
        const QJsonObject info = params.value(u"clientInfo").toObject();
        client->app = (info.value(u"title").toString().isEmpty() ? info.value(u"name").toString() : info.value(u"title").toString())
            + (info.value(u"version").toString().isEmpty() ? QString() : u" "_s + info.value(u"version").toString());
        if (!m_session->isRunning()) {
            note(u"%1 started the agent"_s.arg(client->device));
            m_session->startChat();
        }
        if (!settleInitialize(socket, id)) {
            m_waitingForAgent.append({guard, id});
        }
        return;
    }
    if (method == u"authenticate"_s) {
        sendResult(socket, id, QJsonObject());
        return;
    }
    if (method == u"_plasmallm/agents"_s) {
        // Version 15: the agents a new tab can run. A fresher registry, if
        // one is due, comes in the background for the next time.
        if (m_catalog) {
            m_catalog->refresh();
        }
        sendResult(socket,
                   id,
                   QJsonObject{{u"agents"_s, m_catalog ? m_catalog->agentsJson() : QJsonArray()}, {u"defaultAgent"_s, AgentCatalog::defaultId()}});
        return;
    }
    if (method == u"_plasmallm/show_tab"_s || method == u"_plasmallm/close_tab"_s) {
        onTabRequest(socket, id, method, params);
        return;
    }
    if (method == u"_plasmallm/break"_s) {
        onBreakRequest(socket, id, params); // version 19
        return;
    }
    if (method == u"_plasmallm/todo"_s) {
        onTodoRequest(socket, id, params); // version 17
        return;
    }
    if (method == u"_plasmallm/history"_s) {
        onHistoryRequest(socket, id, params); // version 22
        return;
    }
    if (method == u"_plasmallm/blast_not_a_problem"_s) {
        onBlastRequest(socket, id, params); // version 24
        return;
    }
    if (method == u"_plasmallm/model_switch_answer"_s) {
        onSwitchAnswer(socket, id, params); // version 30
        return;
    }
    if (method == u"_plasmallm/put_file"_s) {
        onPutFileRequest(socket, id, params); // version 31
        return;
    }
    if (method == u"_plasmallm/journal"_s) {
        onJournalRequest(socket, id, params); // version 31
        return;
    }
    if (method == u"_plasmallm/get_file"_s) {
        onGetFileRequest(socket, id, params); // version 33
        return;
    }
    if (method == u"_plasmallm/list_files"_s) {
        onListFilesRequest(socket, id, params); // version 33
        return;
    }
    // The tab this device follows: its own (version 25), or the front tab.
    AgentSession *tab = tabOf(*client);
    if (method == u"session/list"_s) {
        // Its tab's agent's chats.
        const QString wantedCwd = params.value(u"cwd").toString();
        tab->forwardRequest(
            method,
            params,
            [this, guard, id, wantedCwd](const QJsonValue &result) {
                // Titles without the app's first-message instructions, and only
                // chats for the requested folder (some agents ignore params.cwd).
                QJsonObject page = result.toObject();
                QJsonArray filtered;
                for (const QJsonValue &v : page.value(u"sessions").toArray()) {
                    QJsonObject entry = v.toObject();
                    const QString entryCwd = entry.value(u"cwd").toString();
                    if (!wantedCwd.isEmpty() && !entryCwd.isEmpty() && !AgentSession::sameFolder(entryCwd, wantedCwd)) {
                        continue;
                    }
                    if (entry.value(u"title").isString()) {
                        entry.insert(u"title"_s, AgentSession::cleanChatTitle(entry.value(u"title").toString()));
                    }
                    filtered.append(entry);
                }
                // Filtering can leave a page empty while nextCursor is still
                // set; devices may need to request the next page to find this
                // folder's chats.
                page.insert(u"sessions"_s, filtered);
                sendResult(guard, id, page);
            },
            [this, guard, id](int code, const QString &message) {
                sendError(guard, id, code, message);
            });
        return;
    }
    if (method == u"session/new"_s || method == u"session/load"_s || method == u"session/resume"_s) {
        openChat(socket, id, method, params);
        return;
    }

    // The rest are about the chat open here.
    const QString sessionId = params.value(u"sessionId").toString();
    if (method == u"session/close"_s) {
        if (sessionId == client->sessionId) {
            client->sessionId.clear(); // the chat stays open here
        }
        sendResult(socket, id, QJsonObject());
        return;
    }
    static const QStringList chatMethods{u"session/prompt"_s, u"session/cancel"_s, u"session/set_mode"_s, u"session/set_config_option"_s,
                                         u"_session/steering"_s};
    if (!chatMethods.contains(method)) {
        sendError(socket, id, MethodNotFoundCode, u"Plasma LLM doesn't support %1 from a phone."_s.arg(method), u"unsupported"_s);
        return;
    }
    if (sessionId.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, u"Which chat? (no sessionId)"_s, u"invalid_params"_s);
        return;
    }
    // Another tab's turn can be stopped too (version 13); its own tab's goes on below.
    if (method == u"session/cancel"_s && sessionId != tab->sessionId() && stopTurn(socket, sessionId)) {
        sendResult(socket, id, QJsonObject());
        return;
    }
    if (sessionId != tab->sessionId()) {
        sendError(socket,
                  id,
                  InvalidParamsCode,
                  u"Plasma LLM has another chat open now. Open this one again, or start a new one, to go on."_s,
                  u"not_open_chat"_s,
                  QJsonValue(tab->sessionId()));
        return;
    }
    client->sessionId = sessionId;

    if (method == u"session/prompt"_s) {
        // The user's /all or /msg (protocol 29): Plasma LLM sends it to the
        // tabs, as from the window's message box, and the turn ends at once,
        // so it is taken even while this tab or this device's prompt works.
        const QJsonArray prompt = params.value(u"prompt").toArray();
        const QString first = prompt.isEmpty() ? QString() : prompt.first().toObject().value(u"text").toString();
        if (AgentSession::isTabsCommand(first)) {
            if (prompt.size() > 1) {
                sendError(socket, id, InvalidParamsCode, u"/all and /msg send only text from a device."_s, u"invalid_params"_s, QJsonValue(sessionId));
                return;
            }
            const AgentSession::TabsMessage sent = tab->sendToTabsCommand(first);
            if (!sent.error.isEmpty()) {
                sendError(socket,
                          id,
                          InvalidParamsCode,
                          sent.error,
                          sent.badName ? u"unknown_tab"_s : u"invalid_params"_s,
                          QJsonValue(sessionId));
                return;
            }
            note(u"%1 from %2"_s.arg(first.first(4), client->device), tab);
            const QJsonObject done{{u"to"_s, QJsonArray::fromStringList(sent.now)},
                                   {u"later"_s, QJsonArray::fromStringList(sent.later)},
                                   {u"text"_s, sent.said}};
            sendResult(socket,
                       id,
                       QJsonObject{{u"stopReason"_s, u"end_turn"_s}, {u"_meta"_s, QJsonObject{{u"plasmallm"_s, QJsonObject{{u"sent"_s, done}}}}}});
            return;
        }
        if (!client->promptId.isNull() && !client->promptId.isUndefined()) {
            sendError(socket, id, InternalErrorCode, u"A prompt from this device is still running."_s, u"busy"_s, QJsonValue(sessionId));
            return;
        }
        m_promptOrigin = socket;
        QString reason;
        const QString error = tab->sendPromptBlocks(params.value(u"prompt").toArray(), &reason);
        m_promptOrigin = nullptr;
        if (!error.isEmpty()) {
            sendError(socket,
                      id,
                      reason == u"invalid_params"_s ? InvalidParamsCode : InternalErrorCode,
                      error,
                      reason,
                      QJsonValue(sessionId));
            return;
        }
        const auto again = m_clients.find(socket);
        if (again != m_clients.end()) {
            again->promptId = id;
            again->promptSessionId = sessionId;
            note(u"prompt from %1"_s.arg(again->device), tab);
        }
    } else if (method == u"_session/steering"_s) {
        // Version 23: a message while the agent works, into its turn or
        // kept for its end; as ACP's steering, out of a turn it is for
        // session/prompt.
        const QJsonArray prompt = params.value(u"prompt").toArray();
        if (prompt.isEmpty()) {
            sendError(socket, id, InvalidParamsCode, u"The message is empty."_s, u"invalid_params"_s, QJsonValue(sessionId));
            return;
        }
        m_promptOrigin = socket; // it has its message already
        const bool taken = tab->sendBlocksDuringTurn(prompt, [this, guard, id](const QString &outcome) {
            if (guard) {
                sendResult(guard, id, QJsonObject{{u"outcome"_s, outcome}});
            }
        });
        m_promptOrigin = nullptr;
        if (!taken) {
            sendResult(socket, id, QJsonObject{{u"outcome"_s, u"promptRequired"_s}, {u"reason"_s, u"noRunningTurn"_s}});
        } else if (const auto again = m_clients.find(socket); again != m_clients.end()) {
            note(u"message during the turn from %1"_s.arg(again->device), tab);
        }
    } else if (method == u"session/cancel"_s) {
        tab->cancel();
        sendResult(socket, id, QJsonObject());
    } else if (method == u"session/set_mode"_s) {
        tab->setMode(params.value(u"modeId").toString());
        sendResult(socket, id, QJsonObject());
    } else if (method == u"session/set_config_option"_s) {
        const QJsonValue value = params.value(u"value");
        const bool isBool = value.isBool() || params.value(u"type").toString() == u"boolean"_s;
        tab->changeConfigOption(params.value(u"configId").toString(),
                                      isBool ? QVariant(value.toBool()) : QVariant(value.toString()),
                                      [this, guard, id](const QJsonArray &options, const QString &error) {
                                          if (error.isEmpty()) {
                                              sendResult(guard, id, QJsonObject{{u"configOptions"_s, options}});
                                          } else {
                                              sendError(guard, id, InternalErrorCode, error);
                                          }
                                      });
    }
}

void PhoneHost::openChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params, bool appsRead)
{
    // A tablet offered here counts whatever happens to the request.
    declareTablet(socket, params);
    // Version 34: so do apps' tools; a chat waits for those not known yet,
    // so that it gets them (an agent fixes a chat's tools as it starts).
    if (!appsRead && declareApps(socket, params)) {
        m_heldOpens.append({socket, id, method, params});
        return;
    }
    // Version 31: a new chat's folder made, if the device asks, inside the
    // home folder (a companion app's folder for each character).
    if (method == u"session/new"_s && params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"createFolder").toBool()) {
        if (const QString why = makeChatFolder(params.value(u"cwd").toString().trimmed()); !why.isEmpty()) {
            sendError(socket, id, InvalidParamsCode, why, u"no_folder"_s);
            return;
        }
    }
    // Version 22: how much of the chat's history it wants.
    if (const auto it = m_clients.find(socket); it != m_clients.end()) {
        const QJsonValue wanted = params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"history");
        it->historyLimit = wanted.toString() == u"all"_s ? 0 : wanted.toInt() > 0 ? qMin(wanted.toInt(), 100000) : -1;
    }
    // Version 25: a device follows its own tab, in the window; without tabs
    // there's one chat, so nothing changes.
    if (const auto it = m_clients.constFind(socket); it != m_clients.cend() && it->companion >= OwnTabVersion && !m_tabSessions.isEmpty()) {
        openOwnTab(socket, id, method, params);
        return;
    }
    if (const QString agent = params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"agent").toString();
        method == u"session/new"_s && !agent.isEmpty()) {
        QString cwd = expandHome(params.value(u"cwd").toString().trimmed());
        openAgentTab(socket, id, method, agent, cwd.isEmpty() ? cwd : QDir::cleanPath(cwd), QString(), true,
                     std::clamp(params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"journalEntries").toInt(), 0, 3));
        return;
    }
    const QString asked = params.value(u"sessionId").toString();
    const bool declareOnly = params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"declareOnly").toBool();
    if (m_session && method != u"session/new"_s && !asked.isEmpty() && asked != m_session->sessionId() && !declareOnly) {
        Q_EMIT chatWanted(asked); // another tab may have it
    }
    const auto client = m_clients.find(socket);
    if (!m_session || !m_session->isInitialized()) {
        sendError(socket, id, InternalErrorCode, u"The agent isn't running in Plasma LLM."_s, u"agent_not_running"_s);
        return;
    }
    if (client->opening || client->checking) {
        sendError(socket, id, InvalidParamsCode, u"Still opening the last chat asked for."_s, u"still_opening"_s);
        return;
    }
    // An empty folder means the one open in Plasma LLM.
    QString cwd = expandHome(params.value(u"cwd").toString().trimmed());
    cwd = cwd.isEmpty() ? m_session->currentCwd() : QDir::cleanPath(cwd);
    const bool sameFolder = cwd == m_session->currentCwd();
    if (!sameFolder && !QFileInfo(cwd).isDir()) {
        sendError(socket, id, InvalidParamsCode, u"No such folder on the computer: "_s + cwd, u"no_folder"_s);
        return;
    }
    const AgentSession::Status status = m_session->status();
    const bool chatOpen = !m_session->sessionId().isEmpty() && !m_session->isReplaying()
        && (status == AgentSession::Ready || status == AgentSession::Prompting);
    const bool chatOpening = status == AgentSession::CreatingSession;
    const bool firstOpen = !client->openedOnce;
    client->openedOnce = true;

    if (method == u"session/new"_s) {
        // A plain ACP client's first "new chat" joins the chat open here, so
        // an unchanged DroidACP lands in it: the phone is a second screen. A
        // companion joins with session/load instead, so its "new chat" is new.
        const bool joins = client->companion == 0 && firstOpen && sameFolder;
        if (joins && chatOpen) {
            note(u"%1 joined the chat open here"_s.arg(client->device));
            joinOpenChat(socket, id, method);
            return;
        }
        if (sameFolder && chatOpening && (joins || m_session->sessionId().isEmpty())) {
            waitForChat(socket, id, method, QString()); // a new chat is on its way already
            return;
        }
        waitForChat(socket, id, method, QString());
        note(u"%1 started a new chat"_s.arg(m_clients.value(socket).device));
        m_session->setNextChatFromDevice(m_clients.value(socket).device,
                                         std::clamp(params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"journalEntries").toInt(), 0, 3));
        if (!sameFolder) {
            m_session->setWorkingDirectory(cwd);
            Q_EMIT folderOpened(cwd);
        }
        m_session->newSession();
        return;
    }

    const QString wanted = params.value(u"sessionId").toString();
    if (wanted.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, u"Which chat? (no sessionId)"_s, u"invalid_params"_s);
        return;
    }
    if (wanted == m_session->sessionId() && (chatOpen || chatOpening || m_session->isReplaying())) {
        if (chatOpen) {
            joinOpenChat(socket, id, method);
        } else {
            waitForChat(socket, id, method, wanted);
        }
        return;
    }
    if (method == u"session/resume"_s && params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"declareOnly").toBool()) {
        // Only offering the tablet again: never a reason to open another chat.
        sendError(socket,
                  id,
                  InvalidParamsCode,
                  u"Plasma LLM has another chat open now."_s,
                  u"not_open_chat"_s,
                  QJsonValue(m_session->sessionId()));
        return;
    }
    // Another Claude running that chat (in a terminal, say): never a second
    // one unasked, and nothing changes here until the device chooses.
    const QString how = params.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"openElsewhere").toString();
    if (const std::optional<LiveSessions::Session> other = LiveSessions::find(wanted, m_session->agentProcessId())) {
        if (other->busy() || (how != u"close"_s && how != u"anyway"_s)) {
            note(u"%1 asked for a chat open in another Claude"_s.arg(client->device));
            refuseOpenElsewhere(socket, id, wanted, *other, false);
            return;
        }
        if (how == u"close"_s) {
            note(u"%1 asked to close the other Claude (%2) and open its chat here"_s.arg(client->device, other->describe()));
            client->checking = true;
            const QPointer<QWebSocket> guard(socket);
            LiveSessions::close(*other, this, CloseElsewhereMs, [this, guard, id, method, wanted, cwd, other](bool closed) {
                const auto it = m_clients.find(guard.data());
                if (!guard || it == m_clients.end()) {
                    return;
                }
                it->checking = false;
                if (!closed) {
                    note(u"the other Claude didn't close"_s);
                    refuseOpenElsewhere(guard, id, wanted, *other, true);
                    return;
                }
                openOtherChat(guard, id, method, wanted, cwd);
            });
            return;
        }
        note(u"%1 opens a chat that another Claude has open too"_s.arg(client->device));
    }
    if (!m_session->canListSessions()) {
        openOtherChat(socket, id, method, wanted, cwd);
        return;
    }
    // Opening another chat closes the one open here first, so a chat that's
    // gone (deleted, or never saved) would leave the computer on a new empty
    // chat. Check the agent still has it.
    client->checking = true;
    const QPointer<QWebSocket> guard(socket);
    findChat(m_session, cwd, wanted, QString(), 0, [this, guard, id, method, wanted, cwd](int found) {
        const auto it = m_clients.find(guard.data());
        if (!guard || it == m_clients.end()) {
            return;
        }
        it->checking = false;
        if (found == 0) {
            note(u"%1 asked for a chat that's gone"_s.arg(it->device));
            sendError(guard,
                      id,
                      InvalidParamsCode,
                      u"That chat isn't in the agent's list for this folder (deleted, or never saved). Plasma LLM stays on the chat it has open."_s,
                      u"not_found"_s,
                      QJsonValue(wanted));
            return;
        }
        openOtherChat(guard, id, method, wanted, cwd); // found, or couldn't tell: try
    });
}

void PhoneHost::openOtherChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &wanted, const QString &cwd)
{
    // It may have opened here meanwhile (from the computer, or another device).
    const AgentSession::Status status = m_session->status();
    if (wanted == m_session->sessionId() && !m_session->isReplaying() && (status == AgentSession::Ready || status == AgentSession::Prompting)) {
        joinOpenChat(socket, id, method);
        return;
    }
    waitForChat(socket, id, method, wanted);
    note(u"%1 opened another chat"_s.arg(m_clients.value(socket).device));
    if (cwd != m_session->currentCwd()) {
        m_session->setWorkingDirectory(cwd);
        Q_EMIT folderOpened(cwd);
    }
    m_session->loadSession(wanted); // the window follows
}

void PhoneHost::openOwnTab(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    const QJsonObject plasma = params.value(u"_meta").toObject().value(u"plasmallm").toObject();
    AgentSession *own = tabOf(*client);
    if (!own) {
        sendError(socket, id, InternalErrorCode, u"The agent isn't running in Plasma LLM."_s, u"agent_not_running"_s);
        return;
    }
    if (client->opening || client->checking) {
        sendError(socket, id, InvalidParamsCode, u"Still opening the last chat asked for."_s, u"still_opening"_s);
        return;
    }
    // An empty folder means its tab's.
    QString cwd = expandHome(params.value(u"cwd").toString().trimmed());
    cwd = cwd.isEmpty() ? own->currentCwd() : QDir::cleanPath(cwd);
    if (cwd != own->currentCwd() && !QFileInfo(cwd).isDir()) {
        sendError(socket, id, InvalidParamsCode, u"No such folder on the computer: "_s + cwd, u"no_folder"_s);
        return;
    }
    const QString agent = plasma.value(u"agent").toString();
    client->openedOnce = true;

    if (method == u"session/new"_s) {
        // Version 32: how many of its journal entries the new chat gets back.
        const int entries = std::clamp(plasma.value(u"journalEntries").toInt(), 0, 3);
        // Another agent always gets a tab of its own; so does a new chat
        // when someone else uses this device's tab (rule 1). sameTab (version
        // 32): the device's "start fresh" may replace its tab's chat even in
        // front here, since the person on both is the same; never a busy one.
        if (!agent.isEmpty() || !ownTabFree(socket, plasma.value(u"sameTab").toBool())) {
            openAgentTab(socket, id, method, agent.isEmpty() ? own->agentId() : agent, cwd, QString(), false, entries);
            return;
        }
        waitForChat(socket, id, method, QString());
        note(u"%1 started a new chat"_s.arg(client->device), own);
        own->setNextChatFromDevice(client->device, entries);
        if (cwd != own->currentCwd()) {
            own->setWorkingDirectory(cwd);
            Q_EMIT folderOpened(cwd);
        }
        own->newSession();
        return;
    }

    const QString wanted = params.value(u"sessionId").toString();
    if (wanted.isEmpty()) {
        sendError(socket, id, InvalidParamsCode, u"Which chat? (no sessionId)"_s, u"invalid_params"_s);
        return;
    }
    const bool declareOnly = plasma.value(u"declareOnly").toBool();
    // A tab has it: the device follows that tab, and the front tab stays.
    if (AgentSession *tab = tabSession(wanted)) {
        if (declareOnly && tab != own) {
            sendError(socket, id, InvalidParamsCode, u"Plasma LLM has another chat open now."_s, u"not_open_chat"_s, QJsonValue(own->sessionId()));
            return;
        }
        follow(socket, tab);
        const AgentSession::Status status = tab->status();
        if (!tab->isReplaying() && (status == AgentSession::Ready || status == AgentSession::Prompting)) {
            joinOpenChat(socket, id, method);
            return;
        }
        if (status == AgentSession::AuthRequired) {
            sendError(socket, id, InternalErrorCode, u"Sign in to the agent in Plasma LLM first."_s, u"sign_in_needed"_s, QJsonValue(wanted));
            return;
        }
        waitForChat(socket, id, method, wanted);
        if (status == AgentSession::Stopped || status == AgentSession::Error) {
            note(u"%1 opened the tab's chat again"_s.arg(m_clients.value(socket).device), tab);
            tab->loadSession(wanted); // starts its agent again
        }
        return;
    }
    if (declareOnly) {
        // Only offering the tablet again: never a reason to open another chat.
        sendError(socket, id, InvalidParamsCode, u"Plasma LLM has another chat open now."_s, u"not_open_chat"_s, QJsonValue(own->sessionId()));
        return;
    }
    // Another Claude running that chat (in a terminal, say): never a second
    // one unasked, and nothing changes here until the device chooses.
    const QString how = plasma.value(u"openElsewhere").toString();
    if (const std::optional<LiveSessions::Session> other = LiveSessions::find(wanted, own->agentProcessId())) {
        if (other->busy() || (how != u"close"_s && how != u"anyway"_s)) {
            note(u"%1 asked for a chat open in another Claude"_s.arg(client->device), own);
            refuseOpenElsewhere(socket, id, wanted, *other, false);
            return;
        }
        if (how == u"close"_s) {
            note(u"%1 asked to close the other Claude (%2) and open its chat here"_s.arg(client->device, other->describe()), own);
            client->checking = true;
            const QPointer<QWebSocket> guard(socket);
            LiveSessions::close(*other, this, CloseElsewhereMs, [this, guard, id, method, wanted, cwd, agent, other](bool closed) {
                const auto it = m_clients.find(guard.data());
                if (!guard || it == m_clients.end()) {
                    return;
                }
                it->checking = false;
                if (!closed) {
                    note(u"the other Claude didn't close"_s);
                    refuseOpenElsewhere(guard, id, wanted, *other, true);
                    return;
                }
                openOwnChat(guard, id, method, wanted, cwd, agent);
            });
            return;
        }
        note(u"%1 opens a chat that another Claude has open too"_s.arg(client->device), own);
    }
    // A chat that's gone (deleted, or never saved) would leave a tab on a new
    // empty chat: its tab's agent checks it has it, when that's the agent
    // whose chat it is and it can list them.
    if ((!agent.isEmpty() && agent != own->agentId()) || !own->isInitialized() || !own->canListSessions()) {
        openOwnChat(socket, id, method, wanted, cwd, agent);
        return;
    }
    client->checking = true;
    const QPointer<QWebSocket> guard(socket);
    findChat(own, cwd, wanted, QString(), 0, [this, guard, id, method, wanted, cwd, agent](int found) {
        const auto it = m_clients.find(guard.data());
        if (!guard || it == m_clients.end()) {
            return;
        }
        it->checking = false;
        if (found == 0) {
            note(u"%1 asked for a chat that's gone"_s.arg(it->device), tabOf(*it));
            // As before 25, sessionId names the chat asked for.
            sendError(guard,
                      id,
                      InvalidParamsCode,
                      u"That chat isn't in the agent's list for this folder (deleted, or never saved). Plasma LLM stays on the chat it has open."_s,
                      u"not_found"_s,
                      QJsonValue(wanted));
            return;
        }
        openOwnChat(guard, id, method, wanted, cwd, agent); // found, or couldn't tell: try
    });
}

void PhoneHost::openOwnChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &wanted, const QString &cwd,
                            const QString &agentId)
{
    const auto client = m_clients.find(socket);
    if (client == m_clients.end()) {
        return;
    }
    // It may have opened in a tab meanwhile (from the computer, or another device).
    if (AgentSession *tab = tabSession(wanted)) {
        follow(socket, tab);
        const AgentSession::Status status = tab->status();
        if (!tab->isReplaying() && (status == AgentSession::Ready || status == AgentSession::Prompting)) {
            joinOpenChat(socket, id, method);
        } else {
            waitForChat(socket, id, method, wanted);
        }
        return;
    }
    AgentSession *own = tabOf(*client);
    const bool sameAgent = agentId.isEmpty() || (own && agentId == own->agentId());
    if (own && sameAgent && ownTabFree(socket)) {
        waitForChat(socket, id, method, wanted);
        note(u"%1 opened another chat"_s.arg(client->device), own);
        if (cwd != own->currentCwd()) {
            own->setWorkingDirectory(cwd);
            Q_EMIT folderOpened(cwd);
        }
        own->loadSession(wanted);
        return;
    }
    // Someone else uses its tab, or it's another agent's chat: a new tab in the back.
    openAgentTab(socket, id, method, sameAgent && own ? own->agentId() : agentId, cwd, wanted, false);
}

bool PhoneHost::ownTabFree(QWebSocket *socket, bool evenInFront) const
{
    const auto client = m_clients.constFind(socket);
    if (client == m_clients.cend()) {
        return false;
    }
    // Not the one in front on the computer, nor one whose agent works.
    const AgentSession *own = tabOf(*client);
    if (!own || (own == m_session && !evenInFront) || own->isReplaying()) {
        return false;
    }
    const AgentSession::Status status = own->status();
    if (status != AgentSession::Ready && status != AgentSession::Error && status != AgentSession::Stopped) {
        return false;
    }
    // Nor one another device follows.
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        if (it.key() != socket && it->initialized && tabOf(*it) == own) {
            return false;
        }
    }
    return true;
}

void PhoneHost::findChat(AgentSession *session, const QString &cwd, const QString &sessionId, const QString &cursor, int pages,
                         std::function<void(int)> done)
{
    QJsonObject params{{u"cwd"_s, cwd}};
    if (!cursor.isEmpty()) {
        params.insert(u"cursor"_s, cursor);
    }
    const QPointer<AgentSession> guard(session);
    session->forwardRequest(
        u"session/list"_s,
        params,
        [this, guard, cwd, sessionId, pages, done](const QJsonValue &result) {
            const QJsonObject page = result.toObject();
            const QJsonArray sessions = page.value(u"sessions").toArray();
            for (const QJsonValue &entry : sessions) {
                const QJsonObject obj = entry.toObject();
                const QString entryCwd = obj.value(u"cwd").toString();
                if (!entryCwd.isEmpty() && !AgentSession::sameFolder(entryCwd, cwd)) {
                    continue;
                }
                if (obj.value(u"sessionId").toString() == sessionId) {
                    done(1);
                    return;
                }
            }
            const QString next = page.value(u"nextCursor").toString();
            if (next.isEmpty()) {
                done(0);
            } else if (pages + 1 >= MaxListPages || !guard) {
                done(-1);
            } else {
                findChat(guard, cwd, sessionId, next, pages + 1, done);
            }
        },
        [done](int, const QString &) {
            done(-1);
        });
}

void PhoneHost::refuseOpenElsewhere(QWebSocket *socket, const QJsonValue &id, const QString &wanted, const LiveSessions::Session &other, bool closeFailed)
{
    const QString where = other.describe().isEmpty() ? QString() : QString(u" ("_s + other.describe() + u")"_s);
    QString message;
    if (closeFailed) {
        message = u"The other Claude%1 didn't close. Close it there (/exit), then try again."_s.arg(where);
    } else if (other.busy()) {
        message = u"That chat is working in another Claude%1. Opening it here now would split the conversation; try again when it has finished."_s.arg(where);
    } else {
        message = u"That chat is open in another Claude%1. Close that one, or open it here anyway."_s.arg(where);
    }
    // sessionId is the chat the computer stays on, as with open_failed, so a
    // companion that doesn't know this reason shows that chat again: on
    // version 25, its own tab's.
    const auto client = m_clients.constFind(socket);
    const AgentSession *own = client != m_clients.cend() ? tabOf(*client) : m_session.data();
    const QString open = own ? own->sessionId() : QString();
    sendError(socket,
              id,
              closeFailed ? InternalErrorCode : InvalidParamsCode,
              message,
              closeFailed ? u"close_failed"_s : u"open_elsewhere"_s,
              open.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(open),
              QJsonObject{{u"requested"_s, wanted}, {u"elsewhere"_s, other.toJson()}});
}

void PhoneHost::waitForChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &wanted)
{
    const auto client = m_clients.find(socket);
    client->opening = true;
    client->openId = id;
    client->openMethod = method;
    client->openWanted = wanted;
    client->sessionId.clear(); // the replay comes in one go when the chat is open
    const QPointer<QWebSocket> guard(socket);
    QTimer::singleShot(OpenTimeoutMs, socket, [this, guard, id] {
        const auto it = m_clients.find(guard.data());
        if (guard && it != m_clients.end() && it->opening && it->openId == id) {
            it->opening = false;
            const QString tabId = std::exchange(it->openTabId, {});
            sendError(guard,
                      id,
                      InternalErrorCode,
                      u"Plasma LLM took too long to open the chat."_s,
                      u"open_failed"_s,
                      QJsonValue(QJsonValue::Undefined),
                      tabId.isEmpty() ? QJsonObject() : QJsonObject{{u"tabId"_s, tabId}});
        }
    });
}

void PhoneHost::openAgentTab(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &agentId, const QString &cwd,
                             const QString &chatId, bool front, int journalEntries)
{
    const auto client = m_clients.find(socket);
    if (m_tabSessions.isEmpty()) {
        sendError(socket, id, MethodNotFoundCode, u"Only Plasma LLM's window has tabs for other agents."_s, u"unsupported"_s);
        return;
    }
    if (!m_catalog || !m_catalog->has(agentId)) {
        sendError(socket, id, InvalidParamsCode, u"Plasma LLM doesn't know the agent “%1”."_s.arg(agentId), u"unknown_agent"_s);
        return;
    }
    if (client->opening || client->checking) {
        sendError(socket, id, InvalidParamsCode, u"Still opening the last chat asked for."_s, u"still_opening"_s);
        return;
    }
    // An empty folder means the device's tab's.
    const AgentSession *base = tabOf(*client);
    const QString folder = cwd.isEmpty() && base ? base->currentCwd() : cwd;
    if (!QFileInfo(folder).isDir()) {
        sendError(socket, id, InvalidParamsCode, u"No such folder on the computer: "_s + folder, u"no_folder"_s);
        return;
    }
    // Nothing opens for an agent that can't start (one Plasma LLM can't install yet).
    if (const QString problem = m_catalog->problem(agentId); !problem.isEmpty()) {
        sendError(socket, id, InternalErrorCode, problem, u"agent_unavailable"_s);
        return;
    }
    note(u"%1 opened a tab with %2 in %3%4"_s.arg(client->device, m_catalog->name(agentId), folder, front ? QString() : u", in the back"_s));
    const AgentSession *frontBefore = m_session;
    const QList<QPointer<AgentSession>> before = m_tabSessions;
    Q_EMIT tabWanted(agentId, folder, chatId, front);
    // The window added the tab (and watches it) before this returns.
    AgentSession *opened = nullptr;
    if (front) {
        if (m_session && m_session != frontBefore && m_session->agentId() == agentId) {
            opened = m_session;
        }
    } else {
        for (const QPointer<AgentSession> &tab : std::as_const(m_tabSessions)) {
            if (tab && !before.contains(tab) && tab->agentId() == agentId && m_watches.contains(tab.data())) {
                opened = tab;
            }
        }
    }
    if (!opened || !m_clients.contains(socket)) {
        sendError(socket, id, InternalErrorCode, u"Plasma LLM couldn't open a tab."_s, u"open_failed"_s);
        return;
    }
    if (chatId.isEmpty()) {
        opened->setNextChatFromDevice(QString(), journalEntries); // its own tab, so no line about it
    }
    Q_EMIT folderOpened(folder);
    if (!front) {
        follow(socket, opened);
    }
    const auto again = m_clients.find(socket);
    again->openedOnce = true;
    waitForChat(socket, id, method, chatId);
    again->openTabId = opened->tabId();
    // An agent that can't start says so at once, and one that needs signing in too.
    const AgentSession::Status status = opened->status();
    if (status == AgentSession::Error || status == AgentSession::AuthRequired) {
        failOpening(opened, opened->statusMessage(), status == AgentSession::AuthRequired ? u"sign_in_needed"_s : u"open_failed"_s);
    }
}

void PhoneHost::onBreakRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params)
{
    // One chat, without tabs, has no strip of tabs, so no room.
    if (m_tabSessions.isEmpty()) {
        sendError(socket, id, MethodNotFoundCode, u"The break room is only in Plasma LLM's window."_s, u"unsupported"_s);
        return;
    }
    const QString tabId = params.value(u"tabId").toString();
    if (tabId.isEmpty() || !params.value(u"onBreak").isBool()) {
        sendError(socket, id, InvalidParamsCode, u"Which tab, and on a break or not? (tabId, onBreak)"_s, u"invalid_params"_s);
        return;
    }
    AgentSession *tab = tabById(tabId);
    if (!tab) {
        sendError(socket, id, InvalidParamsCode, u"There's no such tab."_s, u"no_tab"_s);
        return;
    }
    const bool onBreak = params.value(u"onBreak").toBool();
    note(u"%1 sent %2 %3"_s.arg(m_clients.value(socket).device, tab->shownTitle().isEmpty() ? tabId : tab->shownTitle(),
                                 onBreak ? u"to the break room"_s : u"back to work"_s));
    tab->setOnBreak(onBreak); // the state goes to everyone (onBreakChanged)
    sendResult(socket, id, QJsonObject());
    m_tabsTimer.start(); // also when nothing changed, so the sender's view is current
}

AgentSession *PhoneHost::tabById(const QString &tabId) const
{
    for (const QPointer<AgentSession> &session : m_tabSessions) {
        if (session && session->tabId() == tabId) {
            return session;
        }
    }
    return nullptr;
}

void PhoneHost::onTabRequest(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params)
{
    const QString tabId = params.value(u"tabId").toString();
    AgentSession *tab = tabById(tabId);
    if (!tab) {
        sendError(socket, id, InvalidParamsCode, u"Plasma LLM has no such tab now."_s, u"no_tab"_s);
        return;
    }
    const QString device = m_clients.value(socket).device;
    if (method == u"_plasmallm/show_tab"_s) {
        if (tab != m_session) {
            note(u"%1 brought %2's tab to the front"_s.arg(device, QFileInfo(tab->currentCwd()).fileName()));
            Q_EMIT tabShowWanted(tabId);
        }
        if (tab != m_session) {
            sendError(socket, id, InternalErrorCode, u"Plasma LLM couldn't show that tab."_s, u"open_failed"_s);
            return;
        }
        sendResult(socket, id, QJsonObject());
        return;
    }
    if (m_tabSessions.size() < 2) {
        sendError(socket, id, InvalidParamsCode, u"That's Plasma LLM's last tab, which stays open."_s, u"last_tab"_s);
        return;
    }
    // A working agent is stopped only when the device says so (after asking the user).
    if (tab->status() == AgentSession::Prompting && !params.value(u"force"_s).toBool()) {
        sendError(socket, id, InternalErrorCode, u"That tab's agent is working. Close it anyway with force: true."_s, u"busy"_s,
                  tab->sessionId().isEmpty() ? QJsonValue() : QJsonValue(tab->sessionId()));
        return;
    }
    note(u"%1 closed %2's tab"_s.arg(device, QFileInfo(tab->currentCwd()).fileName()));
    Q_EMIT tabCloseWanted(tabId);
    if (tabById(tabId)) {
        sendError(socket, id, InternalErrorCode, u"Plasma LLM couldn't close that tab."_s, u"tab_not_closed"_s);
        return;
    }
    sendResult(socket, id, QJsonObject());
}

void PhoneHost::joinOpenChat(QWebSocket *socket, const QJsonValue &id, const QString &method)
{
    const auto client = m_clients.find(socket);
    AgentSession *tab = tabOf(*client);
    const QString sessionId = tab->sessionId();
    const bool newTab = !std::exchange(client->openTabId, {}).isEmpty();
    const bool ownTabs = client->companion >= OwnTabVersion;
    client->opening = false;
    client->sessionId = sessionId;

    // The chat so far, as the agent sent it (and the prompts sent to it), so the
    // phone shows what the window shows: all of it, or its last messages
    // (version 22). session/resume means the phone has it.
    QJsonObject history;
    if (method != u"session/resume"_s) {
        history = sendHistory(socket, tab, client->historyLimit);
    }
    QJsonObject result = tab->sessionSetupJson();
    if (method == u"session/new"_s) {
        result.insert(u"sessionId"_s, sessionId);
    }
    // Version 15: the tab the chat is in (tabs[].tabId); 25: whether it was
    // opened for this device.
    QJsonObject meta = result.value(u"_meta").toObject();
    QJsonObject plasma = meta.value(u"plasmallm").toObject();
    plasma.insert(u"tabId"_s, tab->tabId());
    if (ownTabs && newTab) {
        plasma.insert(u"newTab"_s, true);
    }
    if (!history.isEmpty()) {
        plasma.insert(u"history"_s, history);
    }
    meta.insert(u"plasmallm"_s, plasma);
    result.insert(u"_meta"_s, meta);
    sendResult(socket, id, result);

    // Then what is going on now: an approval waiting, a turn running.
    const QHash<QString, QJsonObject> pending = tab->pendingPermissionRequests();
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        offerPermission(socket, tab, it.key(), it.value());
    }
    if (tab->status() == AgentSession::Prompting) {
        QJsonObject started = turnStarted(tab);
        if (ownTabs) {
            started.insert(u"tabId"_s, tab->tabId());
        }
        sendNotification(socket, u"_plasmallm/turn"_s, started);
    }
    const auto again = m_clients.find(socket);
    if (again != m_clients.end()) {
        again->lastState = stateJson(*again);
        sendNotification(socket, u"_plasmallm/state"_s, again->lastState);
    }
    m_tabsTimer.start(); // the others' `devices`
}

void PhoneHost::finishOpening(AgentSession *tab)
{
    const QString sessionId = tab->sessionId();
    const QList<QWebSocket *> sockets = m_clients.keys();
    for (QWebSocket *socket : sockets) {
        const auto client = m_clients.find(socket);
        if (client == m_clients.end() || !client->opening || tabOf(*client) != tab) {
            continue;
        }
        if (!client->openWanted.isEmpty() && client->openWanted != sessionId) {
            // That chat couldn't be opened, so Plasma LLM started a new one.
            client->opening = false;
            client->openedOnce = false; // its next "new chat" joins the new one
            sendError(socket,
                      client->openId,
                      InternalErrorCode,
                      u"Plasma LLM couldn't open that chat, so it started a new one."_s,
                      u"open_failed"_s,
                      QJsonValue(sessionId));
            continue;
        }
        joinOpenChat(socket, client->openId, client->openMethod);
    }
}

void PhoneHost::failOpening(AgentSession *tab, const QString &message, const QString &reason, bool olderOnly)
{
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (it->opening && (olderOnly ? it->companion < OwnTabVersion : tabOf(*it) == tab)) {
            it->opening = false;
            // Version 15: the tab opened for it, so the device can offer to close it.
            const QString tabId = std::exchange(it->openTabId, {});
            sendError(it.key(),
                      it->openId,
                      InternalErrorCode,
                      message,
                      reason,
                      QJsonValue(QJsonValue::Undefined),
                      tabId.isEmpty() ? QJsonObject() : QJsonObject{{u"tabId"_s, tabId}});
        }
    }
}

void PhoneHost::endPrompts(AgentSession *tab, const QString &message, const QString &reason)
{
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (!it->promptId.isNull() && !it->promptId.isUndefined() && tabOf(*it) == tab) {
            sendError(it.key(), it->promptId, InternalErrorCode, message, reason);
            it->promptId = QJsonValue();
        }
    }
}

void PhoneHost::askPermission(QWebSocket *socket, AgentSession *session, const QString &key, const QJsonObject &params)
{
    const auto client = m_clients.find(socket);
    if (client == m_clients.end()) {
        return;
    }
    const int requestId = ++m_nextRequestId;
    client->permissionRequests.insert(requestId, PermissionRef{session->tabId(), key});
    sendJson(socket, QJsonObject{{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, requestId}, {u"method"_s, u"session/request_permission"_s}, {u"params"_s, params}});
}

QJsonObject PhoneHost::turnStarted(const AgentSession *session) const
{
    return QJsonObject{{u"sessionId"_s, session->sessionId()},
                       {u"state"_s, u"started"_s},
                       {u"by"_s, session->turnStartedByApp() ? u"app"_s : u"user"_s}};
}

void PhoneHost::sendTurn(const AgentSession *session, const QString &tabId, const QJsonObject &turn)
{
    const QList<QWebSocket *> shown = viewers(session);
    QJsonObject tagged = turn;
    tagged.insert(u"tabId"_s, tabId);
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        // Version 25: every tab's turns, with the tab, for notifications and
        // the tablet; a device shows only its own chat's.
        const bool ownTabs = it->companion >= OwnTabVersion;
        if (shown.contains(it.key()) || (ownTabs && it->initialized)) {
            sendNotification(it.key(), u"_plasmallm/turn"_s, ownTabs ? tagged : turn);
        }
    }
}

QJsonObject PhoneHost::stateJson(const Client &client) const
{
    // Its tab's chat: the front tab's before version 25.
    const AgentSession *own = tabOf(client);
    const bool ownTabs = client.companion >= OwnTabVersion;
    if (!own) {
        return {};
    }
    // The window's tabs (version 8); the one chat otherwise.
    QList<QPointer<AgentSession>> sessions;
    for (const QPointer<AgentSession> &session : m_tabSessions) {
        if (session) {
            sessions.append(session);
        }
    }
    if (sessions.isEmpty()) {
        sessions.append(m_session);
    }
    QJsonArray tabs;
    for (const QPointer<AgentSession> &session : std::as_const(sessions)) {
        QJsonObject tab{
            {u"sessionId"_s, session->sessionId()},
            {u"cwd"_s, session->currentCwd()},
            {u"title"_s, session->shownTitle()},
            {u"busy"_s, session->status() == AgentSession::Prompting},
            {u"front"_s, session == m_session},
            // Version 15: which agent (an id from _plasmallm/agents), and the
            // tab's own id for show_tab and close_tab, also before it has a chat.
            {u"agentId"_s, session->agentId()},
            {u"tabId"_s, session->tabId()},
            // Whether its chat has the tablet's tools (an agent without HTTP
            // MCP servers doesn't), false until its chat has started.
            {u"tabletTools"_s, session->tabletListed()},
            // Version 34: the apps whose tools its chat has (their kinds).
            {u"apps"_s, QJsonArray::fromStringList(session->appsListed())},
            // Version 9: for the devices' pixel people.
            {u"agent"_s, QJsonObject{{u"name"_s, session->agentInfoName()}, {u"title"_s, session->agentInfoTitle()}}},
            {u"activity"_s, session->activity()},
            {u"detail"_s, session->activityDetail()},
        };
        // Version 29: its name for /msg and notes ("plasmaLLM 2"), in the window.
        if (const NoteBoard *board = session->noteBoard()) {
            tab.insert(u"name"_s, board->nameOf(session));
        }
        // The tablet's own title for the call ("Read the screen").
        if (const QString call = tabletCallOf(session); session->status() == AgentSession::Prompting && !call.isEmpty()) {
            tab.insert(u"activity"_s, u"tablet"_s);
            tab.insert(u"detail"_s, call);
        }
        if (const QString model = session->modelName(); !model.isEmpty()) {
            tab.insert(u"model"_s, model);
        }
        // Version 10: the look the agent chose for itself, once (src/pixelpeople.cpp);
        // 11: with its shirt's colour, when it chose one.
        if (const QJsonObject person = session->pixelPerson(); !person.isEmpty()) {
            tab.insert(u"person"_s, person);
        }
        // Version 19: its person is in the break room.
        if (session->onBreak()) {
            tab.insert(u"onBreak"_s, true);
        }
        if (session->contextSize() > 0) {
            tab.insert(u"context"_s, int(qBound(qint64(0), session->contextUsed() * 100 / session->contextSize(), qint64(100))));
        }
        // Version 26: when its prompt cache goes cold (Claude only).
        // Version 27: after a compaction too, cold from its time on (the
        // next request sends only the summary), so it isn't drawn as the
        // agent's plain bar, which looks like a full meter.
        if (const QVariantMap cache = session->promptCache(); cache.value(u"tokens"_s).toLongLong() > 0 || cache.value(u"compacted"_s).toBool()) {
            QJsonObject sent{{u"coldAt"_s, cache.value(u"coldAt"_s).toLongLong()},
                             {u"ttl"_s, cache.value(u"ttl"_s).toInt()},
                             {u"tokens"_s, cache.value(u"tokens"_s).toLongLong()}};
            if (cache.value(u"compacted"_s).toBool()) {
                sent.insert(u"compacted"_s, true);
            }
            tab.insert(u"cache"_s, sent);
        }
        // Version 25: how many devices follow it, this one included.
        if (ownTabs) {
            tab.insert(u"devices"_s, followers(session));
        }
        tabs.append(tab);
    }
    QJsonObject state{
        {u"sessionId"_s, own->sessionId()},
        {u"cwd"_s, own->currentCwd()},
        {u"title"_s, own->shownTitle()},
        {u"busy"_s, own->status() == AgentSession::Prompting},
        {u"tabletTools"_s, m_tabletTools},
        {u"tabs"_s, tabs},
    };
    if (ownTabs) {
        state.insert(u"tabId"_s, own->tabId());
    }
    // Version 34: the apps this device offers, and how each is doing here.
    if (const QJsonObject apps = appsState(client); !apps.isEmpty()) {
        state.insert(u"apps"_s, apps);
    }
    // Version 28: the account's Claude plan use, as the last Claude reply in
    // any tab gave it (the same for every tab, so not in each of tabs).
    if (const QVariantMap plan = PlanUsage::instance()->values(); !plan.isEmpty()) {
        state.insert(u"plan"_s, QJsonObject::fromVariantMap(plan));
    }
    return state;
}

void PhoneHost::sendState()
{
    // Every change to who follows which tab ends here, through m_tabsTimer
    // or setSession.
    updateTabDevices();
    if (!m_session || m_clients.isEmpty()) {
        return;
    }
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (!it->initialized) {
            continue;
        }
        // Each device's own (version 25), each the front tab's before.
        const QJsonObject state = stateJson(*it);
        if (it->lastState != state) {
            it->lastState = state;
            sendNotification(it.key(), u"_plasmallm/state"_s, state);
        }
    }
}

void PhoneHost::updateTabDevices()
{
    QVariantMap tabs;
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        const AgentSession *tab = it->initialized ? tabOf(*it) : nullptr;
        if (!tab) {
            continue;
        }
        QVariantList devices = tabs.value(tab->tabId()).toList();
        devices.append(QVariantMap{{u"name"_s, it->device}, {u"tablet"_s, it.key() == m_tablet.socket.data()}});
        tabs.insert(tab->tabId(), devices);
    }
    if (tabs != m_tabDevices) {
        m_tabDevices = tabs;
        Q_EMIT tabDevicesChanged();
    }
}

// ---------------------------------------------------------------- from the session

void PhoneHost::onAgentUpdate(AgentSession *session, const QJsonObject &params)
{
    const QString sessionId = params.value(u"sessionId").toString();
    if (sessionId.isEmpty()) {
        return;
    }
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        // The device whose message this is has it (a message into a turn).
        if (!it->opening && it->sessionId == sessionId && tabOf(*it) == session && it.key() != m_promptOrigin) {
            sendNotification(it.key(), u"session/update"_s, params);
        }
    }
    // A person's message during a turn (steered), or from the Claude app; not
    // the app's own (its ids start "plasmallm-"), and not a chat's replay.
    const QJsonObject update = params.value(u"update").toObject();
    if (update.value(u"sessionUpdate").toString() == u"user_message_chunk"_s && !session->isReplaying()) {
        const bool steered = update.value(u"_meta").toObject().value(u"plasmallm").toObject().value(u"steered").toBool();
        if (steered || !update.value(u"messageId").toString().startsWith(u"plasmallm-"_s)) {
            tellTablet(session, QJsonArray{update.value(u"content")});
        }
    }
}

void PhoneHost::tellTablet(const AgentSession *session, const QJsonArray &blocks)
{
    // Only the tablet's connection on version 25, and only for a chat it
    // doesn't show, where the message itself reaches it.
    QWebSocket *tablet = m_tablet.socket.data();
    const auto client = tablet ? m_clients.constFind(tablet) : m_clients.cend();
    if (client == m_clients.cend() || !client->initialized || client->companion < OwnTabVersion || session->sessionId().isEmpty()
        || viewers(session).contains(tablet)) {
        return;
    }
    QStringList texts;
    for (const QJsonValue &block : blocks) {
        if (block.toObject().value(u"type").toString() == u"text"_s) {
            texts.append(block.toObject().value(u"text").toString());
        }
    }
    if (texts.isEmpty()) {
        return;
    }
    sendNotification(tablet,
                     u"_plasmallm/person_message"_s,
                     QJsonObject{{u"sessionId"_s, session->sessionId()}, {u"tabId"_s, session->tabId()}, {u"text"_s, texts.join(u"\n\n"_s)}});
}

void PhoneHost::onPromptSent(AgentSession *session, const QJsonArray &blocks, const QString &messageId)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    const QString sessionId = session->sessionId();
    watch->turnSessionId = sessionId;
    // The turn opens, then the other screens get what was sent, as a
    // replay would show it; so a turn looks the same on every screen.
    sendTurn(session, session->tabId(), turnStarted(session));
    const QList<QWebSocket *> sockets = viewers(session);
    for (QWebSocket *socket : sockets) {
        if (socket != m_promptOrigin) {
            for (const QJsonValue &block : blocks) {
                sendNotification(
                    socket,
                    u"session/update"_s,
                    QJsonObject{{u"sessionId"_s, sessionId},
                                {u"update"_s,
                                 AgentSession::withTabsMark(QJsonObject{
                                     {u"sessionUpdate"_s, u"user_message_chunk"_s}, {u"content"_s, block}, {u"messageId"_s, messageId}})}});
            }
        }
    }
    // A person's message, for the tablet's hold; the app's own (wake_me,
    // after a restart) isn't one.
    if (!blocks.isEmpty() && !session->turnStartedByApp()) {
        tellTablet(session, blocks);
    }
    sendState();
}

void PhoneHost::onPermissionAsked(AgentSession *session, const QString &key, const QJsonObject &params)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    watch->permissionTools.insert(key, params.value(u"toolCall").toObject().value(u"toolCallId").toString());
    const bool tabletAction = isTabletPermission(params);
    if (tabletAction) {
        m_tabletPermissions.insert(permissionId(watch->tabId, key)); // tablet calls wait until it is answered
    }
    const QList<QWebSocket *> sockets = viewers(session);
    for (QWebSocket *socket : sockets) {
        offerPermission(socket, session, key, params);
    }
    // Version 25: the person at the tablet hears that one of its actions
    // waits for approval, whatever chat the tablet shows.
    QWebSocket *tablet = m_tablet.socket.data();
    if (tabletAction && m_tabletApprovalsElsewhere && tablet && !sockets.contains(tablet)) {
        const auto client = m_clients.constFind(tablet);
        if (client != m_clients.cend() && client->initialized && client->companion >= OwnTabVersion) {
            offerPermission(tablet, session, key, params);
        }
    }
}

void PhoneHost::onPermissionSettled(AgentSession *session, const QString &key)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    settlePermission(watch->tabId, key, watch->permissionTools.take(key), session->sessionId());
    if (m_tabletPermissions.remove(permissionId(watch->tabId, key))) {
        sendNextTabletCall();
    }
}

void PhoneHost::settlePermission(const QString &tabId, const QString &key, const QString &toolCallId, const QString &sessionId, QWebSocket *onlyFor)
{
    const QString id = permissionId(tabId, key);
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (onlyFor && it.key() != onlyFor) {
            continue;
        }
        bool asked = it->toldElsewhere.remove(id);
        for (auto request = it->permissionRequests.begin(); request != it->permissionRequests.end();) {
            if (request->tabId == tabId && request->key == key) {
                request = it->permissionRequests.erase(request);
                asked = true;
            } else {
                ++request;
            }
        }
        if (asked) {
            // Answered elsewhere (or the turn ended): a companion closes its prompt.
            sendNotification(it.key(), u"_plasmallm/permission_resolved"_s, QJsonObject{{u"sessionId"_s, sessionId}, {u"toolCallId"_s, toolCallId}});
        }
    }
}

void PhoneHost::onTurnFinished(AgentSession *session, const QString &stopReason)
{
    const QString sessionId = session->sessionId();
    if (TabWatch *watch = watchOf(session)) {
        watch->turnSessionId.clear();
    }
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (!it->promptId.isNull() && !it->promptId.isUndefined() && tabOf(*it) == session) {
            if (stopReason == u"error"_s) {
                sendError(it.key(),
                          it->promptId,
                          InternalErrorCode,
                          u"The turn ended with an error; the chat in Plasma LLM says more."_s,
                          u"turn_error"_s);
            } else {
                sendResult(it.key(), it->promptId, QJsonObject{{u"stopReason"_s, stopReason}});
            }
            it->promptId = QJsonValue();
        }
    }
    sendTurn(session, session->tabId(), QJsonObject{{u"sessionId"_s, sessionId}, {u"state"_s, u"ended"_s}, {u"stopReason"_s, stopReason}});
    sendState();
}

void PhoneHost::onSessionStatus(AgentSession *session)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    const AgentSession::Status status = session->status();
    const bool running = session->isRunning();

    // Phones waiting for the front tab's agent to start and its chat to open.
    if (session == m_session) {
        const auto waiting = std::exchange(m_waitingForAgent, {});
        for (const auto &[socket, id] : waiting) {
            if (socket && !settleInitialize(socket, id)) {
                m_waitingForAgent.append({socket, id});
            }
        }
    }
    if (status == AgentSession::Error || status == AgentSession::AuthRequired) {
        failOpening(session, session->statusMessage(), status == AgentSession::AuthRequired ? u"sign_in_needed"_s : u"open_failed"_s);
    }
    if (status == AgentSession::Ready || status == AgentSession::Prompting) {
        watch->agentWasReady = true;
    }
    if (watch->agentWasRunning && !running && !watch->agentWasReady) {
        // It couldn't start (an agent in a new tab, say): the requests
        // waiting for it fail, and the devices stay on.
        const QString why = status == AgentSession::Error && !session->statusMessage().isEmpty() ? session->statusMessage()
                                                                                                : u"The agent stopped in Plasma LLM."_s;
        failOpening(session, why, u"agent_not_running"_s);
    } else if (watch->agentWasRunning && !running) {
        // Like acp-bridge.js when its agent exits: the phones following that
        // tab reconnect (every phone before version 25 follows the front tab).
        endPrompts(session, u"The agent stopped in Plasma LLM."_s, u"agent_not_running"_s);
        failOpening(session, u"The agent stopped in Plasma LLM."_s, u"agent_not_running"_s);
        const QList<QWebSocket *> sockets = m_clients.keys();
        for (QWebSocket *socket : sockets) {
            const auto client = m_clients.constFind(socket);
            if (client != m_clients.cend() && tabOf(*client) == session) {
                socket->close(QWebSocketProtocol::CloseCodeGoingAway, u"The agent stopped in Plasma LLM"_s);
            }
        }
        watch->agentWasReady = false;
    }
    watch->agentWasRunning = running;
    sendState();
}

AgentSession *PhoneHost::tabSession(const QString &sessionId) const
{
    if (sessionId.isEmpty()) {
        return nullptr;
    }
    if (m_session && m_session->sessionId() == sessionId) {
        return m_session;
    }
    for (const QPointer<AgentSession> &session : m_tabSessions) {
        if (session && session->sessionId() == sessionId) {
            return session;
        }
    }
    return nullptr;
}

bool PhoneHost::stopTurn(QWebSocket *socket, const QString &sessionId)
{
    // Any tab's turn (version 13), so Stop on the tablet can stop the turn
    // using it, which may be a tab's in the back.
    AgentSession *session = tabSession(sessionId);
    if (!session) {
        return false;
    }
    const QString device = m_clients.value(socket).device;
    note(session == m_session ? u"%1 stopped the turn"_s.arg(device)
                              : u"%1 stopped the turn in the tab %2"_s.arg(device, session->pixelLook().value(u"name"_s).toString()));
    session->cancel();
    return true;
}

void PhoneHost::onChatChanged(AgentSession *session)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    const QString sessionId = session->sessionId();
    watch->sessionId = sessionId;
    watch->tabId = session->tabId();
    // Leaving a chat mid-turn (a new chat, or another opened in the tab) ends
    // its turn without an answer from the agent: tell the device whose prompt it was.
    endTabletCalls(u"Plasma LLM opened another chat."_s, [session, sessionId](const TabletCall &call) {
        return call.session == session && call.sessionId != sessionId;
    });
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (!it->promptId.isNull() && !it->promptId.isUndefined() && tabOf(*it) == session && it->promptSessionId != sessionId) {
            sendResult(it.key(), it->promptId, QJsonObject{{u"stopReason"_s, u"cancelled"_s}});
            it->promptId = QJsonValue();
        }
    }
    // And every screen that heard it start hears that the turn is over.
    if (!watch->turnSessionId.isEmpty() && watch->turnSessionId != sessionId) {
        const QJsonObject ended{{u"sessionId"_s, std::exchange(watch->turnSessionId, {})}, {u"state"_s, u"ended"_s}, {u"stopReason"_s, u"cancelled"_s}};
        QJsonObject tagged = ended;
        tagged.insert(u"tabId"_s, watch->tabId);
        for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
            const bool ownTabs = it->companion >= OwnTabVersion;
            if (it->initialized && (ownTabs || tabOf(*it) == session)) {
                sendNotification(it.key(), u"_plasmallm/turn"_s, ownTabs ? tagged : ended);
            }
        }
    }
    sendState();
}

bool PhoneHost::settleInitialize(QWebSocket *socket, const QJsonValue &id)
{
    const AgentSession::Status status = m_session->status();
    if (status == AgentSession::AuthRequired) {
        sendError(socket, id, InternalErrorCode, u"Sign in to the agent in Plasma LLM first."_s, u"sign_in_needed"_s);
        return true;
    }
    if (status == AgentSession::Stopped || (status == AgentSession::Error && !m_session->isInitialized())) {
        sendError(socket,
                  id,
                  InternalErrorCode,
                  u"The agent couldn't start in Plasma LLM: "_s + m_session->statusMessage(),
                  u"agent_not_running"_s);
        return true;
    }
    // Ready or busy: a chat is open. Error after starting: the agent is up,
    // but no chat could be opened; the phone may start one.
    if (m_session->isInitialized() && (status == AgentSession::Ready || status == AgentSession::Prompting || status == AgentSession::Error)) {
        const auto client = m_clients.find(socket);
        if (client == m_clients.end()) {
            return true;
        }
        client->initialized = true;
        // Version 25: it follows the front tab until it opens a chat.
        if (client->companion >= OwnTabVersion) {
            client->tab = m_session;
        }
        sendResult(socket, id, initializeResult(*client));
        m_tabsTimer.start(); // the others' `devices`
        return true;
    }
    return false; // still starting, or a chat is opening
}

void PhoneHost::onModesChanged(AgentSession *session)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    const QString modeId = session->currentModeId();
    if (modeId == watch->lastModeId) {
        return;
    }
    watch->lastModeId = modeId;
    if (modeId.isEmpty()) {
        return;
    }
    const QString sessionId = session->sessionId();
    const QList<QWebSocket *> sockets = viewers(session);
    for (QWebSocket *socket : sockets) {
        sendNotification(socket,
                         u"session/update"_s,
                         QJsonObject{{u"sessionId"_s, sessionId},
                                     {u"update"_s, QJsonObject{{u"sessionUpdate"_s, u"current_mode_update"_s}, {u"currentModeId"_s, modeId}}}});
    }
}

void PhoneHost::sendConfigOptions(AgentSession *session)
{
    TabWatch *watch = watchOf(session);
    if (!watch) {
        return;
    }
    const QJsonArray options = session->sessionSetupJson().value(u"configOptions").toArray();
    if (options == watch->lastConfigOptions) {
        return;
    }
    watch->lastConfigOptions = options;
    if (options.isEmpty()) {
        return;
    }
    const QString sessionId = session->sessionId();
    const QList<QWebSocket *> sockets = viewers(session);
    for (QWebSocket *socket : sockets) {
        sendNotification(socket,
                         u"session/update"_s,
                         QJsonObject{{u"sessionId"_s, sessionId},
                                     {u"update"_s, QJsonObject{{u"sessionUpdate"_s, u"config_option_update"_s}, {u"configOptions"_s, options}}}});
    }
}
