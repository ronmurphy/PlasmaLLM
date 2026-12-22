#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QStringList>
#include <QTcpServer>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>
#include <optional>

#include "agentcatalog.h" // complete for the Q_PROPERTY
#include "agentsession.h"
#include "livesessions.h"

class QFileSystemWatcher;

class McpServer;
class QCryptographicHash;
class QFile;
class QTcpSocket;
class QWebSocket;
class QWebSocketServer;

// Lets DroidACP (on a phone or tablet) use Plasma LLM over Tailscale: the
// phone is a second screen for the chat open here. See
// docs/phone-companion-plan.md.
//
// - It listens only on this computer's Tailscale address, and lets in only
//   devices of the same Tailscale account (`tailscale whois`), so there is no
//   token to hand over.
// - It speaks the protocol of DroidACP's acp-bridge.js: ACP (JSON-RPC 2.0) over
//   a WebSocket, one message per text frame, and GET /droidacp/folders.
// - Towards the phone it plays the agent, passing everything through the
//   AgentSession, so the phone and this window share one agent process and one
//   chat. Extras for a companion app are ACP extensions named _plasmallm/….
class PhoneHost : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(AgentSession *session READ session WRITE setSession NOTIFY sessionChanged)
    Q_PROPERTY(bool enabled READ isEnabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(int port READ port WRITE setPort NOTIFY portChanged)
    // "Off", "Starting…", "Listening on laptop:8766 (Tailscale)", or what is wrong.
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool listening READ isListening NOTIFY statusChanged)
    // The connected devices, by their Tailscale names.
    Q_PROPERTY(QStringList devices READ devices NOTIFY devicesChanged)
    // The agent may use a tablet that a companion offers (protocol version 2;
    // phonetablet.cpp): the "tablet" tools are listed in chats opened from then on.
    Q_PROPERTY(bool tabletTools READ tabletTools WRITE setTabletTools NOTIFY tabletToolsChanged)
    // A tablet action's approval isn't asked on the tablet being driven.
    Q_PROPERTY(bool tabletApprovalsElsewhere READ tabletApprovalsElsewhere WRITE setTabletApprovalsElsewhere NOTIFY tabletApprovalsElsewhereChanged)
    // The offered tablet's name, empty while none is.
    Q_PROPERTY(QString tabletName READ tabletName NOTIFY tabletChanged)
    // The window's tabs' sessions, in order (version 8): their chats go to
    // the devices in _plasmallm/state's `tabs`, so a companion knows which
    // chats open without stopping anything. Empty means just `session`.
    Q_PROPERTY(QList<QObject *> tabSessions READ tabSessions WRITE setTabSessions NOTIFY tabSessionsChanged)
    // The agents a new tab can run, for the devices (companion protocol 15).
    Q_PROPERTY(AgentCatalog *catalog READ catalog WRITE setCatalog NOTIFY catalogChanged)
    // The agent using the tablet in the chat followed (the strip above the
    // message box): its tablet calls in this turn, of at most
    // tabletCallsPerTurn, and the title of the call running or waiting
    // ("Read the screen"), empty between calls.
    Q_PROPERTY(int tabletCallsThisTurn READ tabletCallsThisTurn NOTIFY tabletActivityChanged)
    Q_PROPERTY(int tabletCallsPerTurn READ tabletCallsPerTurn CONSTANT)
    Q_PROPERTY(QString tabletCall READ tabletCall NOTIFY tabletActivityChanged)
    // For the window's marks (TASKLIST item 61): each tab's id (AgentSession::
    // tabId) to the devices following it, as [{name, tablet}], where `tablet`
    // is the one offering its tools. Devices before version 25 follow the
    // front tab.
    Q_PROPERTY(QVariantMap tabDevices READ tabDevices NOTIFY tabDevicesChanged)

public:
    explicit PhoneHost(QObject *parent = nullptr);
    // The companion protocol version it speaks (docs/companion-protocol.md).
    static int protocolVersion();
    ~PhoneHost() override;

    AgentSession *session() const
    {
        return m_session;
    }
    void setSession(AgentSession *session);
    bool isEnabled() const
    {
        return m_enabled;
    }
    void setEnabled(bool enabled);
    int port() const
    {
        return m_port;
    }
    void setPort(int port);
    QString status() const
    {
        return m_status;
    }
    bool isListening() const
    {
        return m_server.isListening();
    }
    QStringList devices() const;
    bool tabletTools() const
    {
        return m_tabletTools;
    }
    void setTabletTools(bool on);
    // The "tablet" MCP server that every tab's chat lists as it starts or
    // loads, whichever tab is in front (each with its own token, which says
    // whose a call is); nullptr while using a tablet is off.
    McpServer *tabletServer();
    // Version 34: the MCP servers of apps on the devices that offered their
    // own tools (phoneapps.cpp), by kind, for a chat starting now: those
    // remembered, switched on and with tools, while phone access is on.
    QList<std::pair<QString, McpServer *>> appServers();
    bool tabletApprovalsElsewhere() const
    {
        return m_tabletApprovalsElsewhere;
    }
    void setTabletApprovalsElsewhere(bool on);
    QString tabletName() const;
    QList<QObject *> tabSessions() const;
    void setTabSessions(const QList<QObject *> &sessions);
    AgentCatalog *catalog() const;
    void setCatalog(AgentCatalog *catalog);
    int tabletCallsThisTurn() const;
    static int tabletCallsPerTurn();
    QString tabletCall() const;
    QVariantMap tabDevices() const
    {
        return m_tabDevices;
    }
    // The tablet call of `session` running, or else its first waiting.
    QString tabletCallOf(const AgentSession *session) const;
    // For the agent's devices tool: phone access's state, the devices
    // connected (their app, since when, the chat each shows) and the latest
    // to leave, with why.
    QString describeDevices() const;

Q_SIGNALS:
    void sessionChanged();
    void enabledChanged();
    void portChanged();
    void statusChanged();
    void devicesChanged();
    // For wake_me: a device connected, or one left.
    void deviceConnected(const QString &device);
    void deviceLeft(const QString &device);
    void tabletToolsChanged();
    void tabletApprovalsElsewhereChanged();
    void tabletChanged();
    void tabletActivityChanged();
    void tabSessionsChanged();
    void tabDevicesChanged();
    // A phone opened a chat in another project folder; the window shows that
    // folder now (and may remember it, like a folder chosen here).
    void folderOpened(const QString &path);
    // A device asks for a chat that isn't the one open. The window brings a
    // tab that has it to the front (setting `session`) before this returns,
    // so the device joins it there instead of a second Claude opening it.
    void chatWanted(const QString &sessionId);
    // Version 15: a device asks for a new tab with this agent (an
    // AgentCatalog id) in this folder. The window opens it and starts its
    // agent before this returns: in front for a device before version 25,
    // in the back for one that follows its own tab (`front` false), with the
    // chat `chatId` (empty: a new chat).
    void tabWanted(const QString &agentId, const QString &cwd, const QString &chatId, bool front);
    // A device asks for this tab (AgentSession::tabId) in front, or closed.
    void tabShowWanted(const QString &tabId);
    void tabCloseWanted(const QString &tabId);
    void catalogChanged();

private:
    // Who is on the other end of a connection, as Tailscale says.
    struct Identity {
        QString login; // the Tailscale account
        QString device; // the machine's name
        qint64 checkedAt = 0;
        // Tailscale answered; false when it couldn't be asked (not running,
        // too slow), which says nothing about whose the device is.
        bool answered = false;
    };
    // An approval a tab's agent asks for: permission keys are counted per
    // tab ("1", "2", …), so the tab says whose.
    struct PermissionRef {
        QString tabId;
        QString key;
    };
    // A connected phone.
    struct Client {
        QString device;
        QString app; // its clientInfo: name and version
        QDateTime connectedAt;
        bool initialized = false;
        // The companion protocol it declared in initialize (_meta.plasmallm),
        // 0 for a plain ACP client.
        int companion = 0;
        // Version 25: the tab it follows, whichever is in front here (see
        // tabOf); an older device follows the front tab.
        AgentSession *tab = nullptr;
        QString sessionId; // the chat it shows
        bool openedOnce = false; // a plain client's first session/new joins the chat open here
        QJsonValue promptId; // its session/prompt, answered when the turn ends
        QString promptSessionId; // the chat that prompt went to
        QHash<int, PermissionRef> permissionRequests; // by our request id
        bool opening = false; // waiting for a chat to open here
        bool checking = false; // checking that the chat it asked for still exists
        QJsonValue openId; // its session/new, load or resume
        QString openMethod;
        QString openWanted; // the chat it asked for (empty: whichever opens)
        QString openTabId; // version 15: the tab opened for it
        QJsonObject lastState; // the last _plasmallm/state it got
        QSet<QString> toldElsewhere; // the approvals it got permission_elsewhere for (permissionId)
        QStringList todoFolders; // version 17: the to-do lists it read, watched for it
        // Everything to it goes in order through this, paced (sendJson).
        QQueue<QJsonObject> outbox;
        // Version 22: the history it asked for with its last session/load or
        // new: -1 none said (the whole of it), 0 "all", N the last N messages.
        int historyLimit = -1;
        // Version 34: the apps it offers (their kinds).
        QStringList appKinds;
    };
    // What phone access keeps of each tab's chat. Every tab's goes to the
    // devices following it (version 25); older devices see the front tab's.
    struct TabWatch {
        QString tabId; // kept for when the tab is gone
        QString sessionId; // its chat, likewise
        std::unique_ptr<QObject> receiver; // its connections
        QMetaObject::Connection destroyedConnection;
        QHash<QString, QString> permissionTools; // permission key -> tool call id
        QString turnSessionId; // the chat whose turn is running, for its "ended"
        QString lastModeId;
        QJsonArray lastConfigOptions;
        QTimer *configTimer = nullptr; // a burst of option changes makes one update
        bool agentWasRunning = false;
        // Its chat opened since: an agent that stops before that (it couldn't
        // start) fails the requests waiting for it, but doesn't close the
        // devices' connections.
        bool agentWasReady = false;
    };
    // The tablet a companion offered (one at a time in protocol version 2).
    struct Tablet {
        QPointer<QWebSocket> socket;
        QString serverId;
        QString name;
        bool checked = false; // its tools/list has been read
        QHash<QString, QJsonObject> tools; // from that list, by name
    };
    // A call to the tablet, waiting or running.
    struct TabletCall {
        int callId = 0; // on the tablet MCP server; 0 for the tools/list check
        QString tool;
        QJsonObject arguments;
        QJsonObject meta;
        QPointer<AgentSession> session; // the tab whose agent called
        QString sessionId;
        QString toolCallId;
        int requestId = 0; // the mcp/message id, once sent
        // One of a file tool's folder_* calls (phonefiles.cpp), with the
        // agent's callId: its answer goes to the transfer, not the agent.
        bool internal = false;
    };
    // Version 34: an app on a device offering its own tools (phoneapps.cpp),
    // while its connection lasts; CompanionApps remembers what was read.
    struct LiveApp {
        QPointer<QWebSocket> socket;
        QString serverId;
        QString name;
        QString version; // of its tool list, as declared
        QString readStep; // "initialize" or "tools/list" on its way
        int readRequestId = 0;
        bool holds = false; // chats being opened wait for this read
        QString instructions; // from its initialize, until its list is read
        std::shared_ptr<QTimer> readTimer;
    };
    // A call to an app's tool, sent and not answered yet.
    struct AppCall {
        QString kind;
        int callId = 0; // on the app's MCP server
        QString tool;
        QPointer<AgentSession> session;
        std::shared_ptr<QTimer> timer;
    };
    // A session/new, load or resume waiting for an app's tools to be read.
    struct HeldOpen {
        QPointer<QWebSocket> socket;
        QJsonValue id;
        QString method;
        QJsonObject params;
    };

    // The agent's list_files, get_file or put_file (phonefiles.cpp), done
    // with TabDesk's folder_* calls, one chunk at a time; one at a time.
    struct Transfer {
        TabletCall call; // the agent's
        QString step; // the folder_* call on its way
        QString name; // the file's on the tablet
        QString localPath; // put: the laptop file; get: where it's saved
        qint64 size = 0;
        qint64 done = 0; // bytes read (get), or written at the tablet (put)
        qint64 chunk = 0; // put: the bytes in the chunk on its way
        QString upload; // put: TabDesk's id for it
        bool retried = false; // once, on changed or upload_gone
        qint64 shownAt = 0; // the last progress sent
        std::shared_ptr<QFile> file; // put: the source; get: the part being written
        std::shared_ptr<QCryptographicHash> hash;
    };

    void restart();
    void stop(const QString &status);
    void setStatus(const QString &status);
    // ok: it ran and said yes (exit 0). answered: it ran to the end, whatever
    // it said; false when it couldn't start, crashed or took too long.
    void runTailscale(const QStringList &args, std::function<void(bool ok, bool answered, const QByteArray &out)> done);
    void whois(const QString &address, std::function<void(const Identity &)> done);

    // Plain connections: the Tailscale check, then a WebSocket or a folder listing.
    void onNewConnection();
    void routeConnection(QTcpSocket *socket, const Identity &identity);
    static void replyHttp(QTcpSocket *socket, int status, const QJsonObject &body);
    void replyFolders(QTcpSocket *socket, const QString &target);
    void onWebSocket();

    // ACP towards a phone.
    void onMessage(QWebSocket *socket, const QString &text);
    void onRequest(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params);
    // `appsRead`: its apps' tools were read (or couldn't be) while it waited.
    void openChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params, bool appsRead = false);
    // Version 15: a new tab with that agent for the device, with the chat
    // `chatId` (empty: a new one); in front, or in the back (version 25).
    void openAgentTab(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &agentId, const QString &cwd,
                      const QString &chatId, bool front, int journalEntries = 0);
    // Version 25: session/new, load and resume of a device that follows its own tab.
    void openOwnTab(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params);
    // Opens a chat no tab has for it: in its own tab when nobody else uses
    // that, otherwise in a new tab in the back (docs/device-own-tab.md, rule 1).
    void openOwnChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &wanted, const QString &cwd,
                     const QString &agentId);
    // Whether a chat may replace the one in the device's own tab: not in
    // front here (unless `evenInFront`, version 32's sameTab), no other
    // device follows it, and its agent isn't busy.
    bool ownTabFree(QWebSocket *socket, bool evenInFront = false) const;
    // The tab a device follows: its own (version 25), or the front tab.
    AgentSession *tabOf(const Client &client) const;
    // How many devices follow that tab.
    int followers(const AgentSession *tab) const;
    // A device on version 25 follows another tab; `closed`: its tab is gone.
    // A turn left ends for it, still running there unless the tab closed.
    void follow(QWebSocket *socket, AgentSession *tab, bool closed = false);
    // _plasmallm/show_tab and _plasmallm/close_tab.
    void onTabRequest(QWebSocket *socket, const QJsonValue &id, const QString &method, const QJsonObject &params);
    AgentSession *tabById(const QString &tabId) const;
    // _plasmallm/break (version 19): a tab's person to the break room or back.
    void onBreakRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    void waitForChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &wanted);
    // The device joins the chat open in the tab it follows.
    void joinOpenChat(QWebSocket *socket, const QJsonValue &id, const QString &method);
    void openOtherChat(QWebSocket *socket, const QJsonValue &id, const QString &method, const QString &wanted, const QString &cwd);
    // Whether `session`'s agent lists the chat for `cwd`: 1 yes, 0 no, -1
    // couldn't tell (the list failed, or has too many pages).
    void findChat(AgentSession *session, const QString &cwd, const QString &sessionId, const QString &cursor, int pages, std::function<void(int)> done);
    // The devices waiting for a chat in `tab` join it, or hear it failed.
    void finishOpening(AgentSession *tab);
    // `olderOnly`: only devices before version 25, which follow the front tab.
    void failOpening(AgentSession *tab, const QString &message, const QString &reason, bool olderOnly = false);
    void endPrompts(AgentSession *tab, const QString &message, const QString &reason);
    QJsonObject initializeResult(const Client &client) const;
    void sendJson(QWebSocket *socket, const QJsonObject &message);
    void pumpOutbox(QWebSocket *socket);
    // phonehistory.cpp (version 22)
    QJsonObject sendHistory(QWebSocket *socket, AgentSession *session, int limit);
    void sendLogEntry(QWebSocket *socket, const QString &sessionId, QJsonObject params, const QJsonObject &marks);
    void onHistoryRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    void sendResult(QWebSocket *socket, const QJsonValue &id, const QJsonValue &result);
    // `reason` goes in data.plasmallm.reason (see docs/companion-protocol.md),
    // with `sessionId` when it names a chat, and `extra`'s fields.
    void sendError(QWebSocket *socket,
                   const QJsonValue &id,
                   int code,
                   const QString &message,
                   const QString &reason = QString(),
                   const QJsonValue &sessionId = QJsonValue(QJsonValue::Undefined),
                   const QJsonObject &extra = {});
    // open_elsewhere (or close_failed): another Claude has the chat asked for.
    void refuseOpenElsewhere(QWebSocket *socket, const QJsonValue &id, const QString &wanted, const LiveSessions::Session &other, bool closeFailed);
    // Answers an initialize once the agent is up and its chat open (so
    // _meta.plasmallm names it), or says why it can't be; false: not yet.
    bool settleInitialize(QWebSocket *socket, const QJsonValue &id);
    void sendNotification(QWebSocket *socket, const QString &method, const QJsonObject &params);
    void askPermission(QWebSocket *socket, AgentSession *session, const QString &key, const QJsonObject &params);
    // The state for that device: its tab's chat, and every tab's.
    QJsonObject stateJson(const Client &client) const;
    // _plasmallm/turn "started", saying who started it: a person ("user", on
    // the computer or a device) or the app itself ("app": wake_me, the message
    // after restart_app).
    QJsonObject turnStarted(const AgentSession *session) const;
    // A turn event of `session`'s chat: to the devices following it, and
    // (version 25) to every other device, with the tab's id.
    void sendTurn(const AgentSession *session, const QString &tabId, const QJsonObject &turn);
    void sendState();
    void updateTabDevices(); // tabDevices, from m_clients

    // Every tab's chat: watched as long as it's a tab.
    void watchSessions();
    void watch(AgentSession *session);
    // Its devices on version 25 move to the front tab.
    void unwatch(AgentSession *session);
    TabWatch *watchOf(const AgentSession *session) const;
    AgentSession *watchedTab(const QString &tabId) const;
    static QString permissionId(const QString &tabId, const QString &key);

    // From a tab's session.
    void onAgentUpdate(AgentSession *session, const QJsonObject &params);
    void onPromptSent(AgentSession *session, const QJsonArray &blocks, const QString &messageId);
    // Version 25: a person's message in a chat the tablet doesn't follow
    // goes to it as _plasmallm/person_message, for its hold.
    void tellTablet(const AgentSession *session, const QJsonArray &blocks);
    void onPermissionAsked(AgentSession *session, const QString &key, const QJsonObject &params);
    void onPermissionSettled(AgentSession *session, const QString &key);
    // Tells the devices asked about it (only `onlyFor`, when given) that the
    // approval is gone.
    void settlePermission(const QString &tabId, const QString &key, const QString &toolCallId, const QString &sessionId,
                          QWebSocket *onlyFor = nullptr);
    void onTurnFinished(AgentSession *session, const QString &stopReason);
    void onSessionStatus(AgentSession *session);
    // A tab's chat changed (another opened in it, or a new one): the turn of
    // the chat left ends for its devices.
    void onChatChanged(AgentSession *session);
    // Another tab came to the front: for the devices following it (before
    // version 25), the computer left `left`'s chat; its turn ends for them,
    // `stillRunning` there.
    void leaveFront(AgentSession *left, bool stillRunning);
    void onModesChanged(AgentSession *session);
    void sendConfigOptions(AgentSession *session);
    // The clients showing the chat of that tab (and not waiting for another).
    QList<QWebSocket *> viewers(const AgentSession *session) const;

    // In the log of the tab in front, or of `session`.
    void note(const QString &line, AgentSession *session = nullptr);

    // The to-do list (phonetodo.cpp, version 17).
    void onTodoRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    // Files for devices (phonestorage.cpp, version 31): a file saved into a
    // chat's folder, a folder's journal, and session/new's folder made
    // (empty if made or already there, else why not).
    void onPutFileRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    void onJournalRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    static QString makeChatFolder(const QString &cwd);
    // Version 33: a file of a chat's folder sent to a device, and a folder's
    // list, straight from the disk (never through the agent).
    void onGetFileRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    void onListFilesRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    // Where a device's path leads, for put_file, get_file and list_files.
    struct DevicePath {
        QString path; // clean and absolute
        QString base; // the folder of the open chat it's in
        AgentSession *tab = nullptr;
        QString reason; // empty when allowed, else the error's reason
        QString message;
    };
    DevicePath devicePath(QWebSocket *socket, const QString &requested);
    // phoneblast.cpp (version 24): blast_radius's card to the devices
    // following its chat, "Not a problem" from a device, and a mark to every
    // device following a chat in that folder.
    void onBlastCard(const QJsonObject &params);
    void onBlastMarked(const QString &folder, const QString &key, bool notAProblem);
    void onBlastRequest(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    // phoneswitch.cpp (version 30): the agent's suggested switch of model to
    // the devices following its chat, and a device's answer.
    void onSwitchCard(const QJsonObject &params);
    void onSwitchAnswer(QWebSocket *socket, const QJsonValue &id, const QJsonObject &params);
    // Watches the lists the devices read, and no others.
    void watchTodoFolders();
    void sendTodoChanged();

    // Apps' own tools (phoneapps.cpp). declareApps registers those offered
    // and is true when the chat being opened should wait for their tools.
    bool declareApps(QWebSocket *socket, const QJsonObject &params);
    void readApp(const QString &kind, const QString &step);
    void appReadEnded(const QString &kind, const QString &failure);
    void releaseHeldOpens();
    void appsGone(QWebSocket *socket);
    McpServer *appServer(const QString &kind);
    void onAppCall(const QString &kind, int callId, const QString &tool, const QJsonObject &arguments, const QJsonObject &meta);
    void onAppCallCancelled(const QString &kind, int callId);
    // True when `message` answered an app's call or read.
    bool onAppAnswer(QWebSocket *socket, const QJsonObject &message);
    // An MCP notification from an app (mcp/message without an id).
    void onAppNotification(QWebSocket *socket, const QJsonObject &params);
    void endAppCalls(const QString &text, const std::function<bool(const AppCall &)> &which);
    void cancelAtApp(const QString &kind, int requestId);
    // Turned off or forgotten in Settings.
    void onAppTurnedOff(const QString &kind);
    void replyToAgent(const AppCall &call, const QJsonObject &result);
    int appTimeoutMs(const QString &kind, const QString &tool, const QJsonObject &arguments) const;
    QString appName(const QString &kind) const;
    QJsonObject appsState(const Client &client) const;

    // The tablet (phonetablet.cpp).
    void updateTabletServer();
    void declareTablet(QWebSocket *socket, const QJsonObject &params);
    void tabletGone(QWebSocket *socket);
    void onTabletCall(int callId, const QString &tool, const QJsonObject &arguments, const QJsonObject &meta);
    void onTabletCallCancelled(int callId);
    void sendNextTabletCall();
    // Emits tabletActivityChanged when what the strip shows changed.
    void updateTabletActivity();
    // True when `message` was the answer to the running tablet call.
    bool onTabletAnswer(QWebSocket *socket, const QJsonObject &message);
    void onTabletTimeout();
    // Ends the running call (cancelled at the tablet) and the waiting ones,
    // telling the agent `text`; with `which`, only the calls it picks.
    void endTabletCalls(const QString &text, const std::function<bool(const TabletCall &)> &which = {});
    // The window's tab (or the one chat, without tabs) with that chat open, if any.
    AgentSession *tabSession(const QString &sessionId) const;
    // Stops the turn of any tab's chat, for a device; false if no tab has it.
    bool stopTurn(QWebSocket *socket, const QString &sessionId);
    // A tab's turns count their own tablet calls and end their own.
    void followTabletTurns(AgentSession *session, QObject *context);
    // Who is calling, for TabDesk to draw: the tab's name, agent, model, person.
    static QJsonObject callerMeta(const AgentSession *session);
    void replyToAgent(const TabletCall &call, const QJsonObject &result);
    void cancelAtTablet(const TabletCall &call);
    int tabletTimeoutMs(const TabletCall &call) const;
    bool isTabletPermission(const QJsonObject &params) const;
    static QString tabletToolOf(const QJsonObject &params);

    // The shared folder's file tools (phonefiles.cpp).
    static bool isFileTool(const QString &tool);
    static const QJsonArray &fileTools();
    // Queues the agent's file tool call; they run one at a time.
    void queueFileCall(const TabletCall &call);
    void startNextTransfer();
    void startTransferStep();
    void sendTransferCall(const QString &tool, const QJsonObject &arguments);
    // The answer to the transfer's running folder_* call: `failure` when
    // there is none (the way there failed, or it timed out).
    void onTransferAnswer(const QString &failure, const QJsonObject &answer);
    // Ends the transfer, telling the agent `result` (none when the agent
    // cancelled it), and starts the next.
    void endTransfer(const std::optional<QJsonObject> &result);
    void transferProgress(bool now);
    QString transferText() const;
    // A put_file approval names the laptop file and its size, for the devices.
    QJsonObject withFileTitle(const QJsonObject &params) const;
    // Asks a device to approve, or tells it the approval is asked elsewhere.
    void offerPermission(QWebSocket *socket, AgentSession *session, const QString &key, const QJsonObject &params);

    QPointer<AgentSession> m_session;
    QList<QPointer<AgentSession>> m_tabSessions;
    QHash<AgentSession *, std::shared_ptr<TabWatch>> m_watches;
    QTimer m_tabsTimer; // a burst of tab changes makes one state
    // The agents' activity changes many times a second: at most one state a
    // second for those (version 9).
    QTimer m_activityTimer;
    void activityChangedSoon();
    bool m_enabled = false;
    int m_port = 8766;
    QString m_status = QStringLiteral("Off");
    QTcpServer m_server;
    QWebSocketServer *m_webSockets = nullptr;
    QTimer m_retryTimer;
    int m_generation = 0; // a restart drops the answers of older tailscale runs
    QString m_address; // this computer's Tailscale address
    Identity m_self;
    QHash<QString, Identity> m_identities; // by address, for a few minutes
    QHash<QString, Identity> m_upgrading; // "address:port" -> who, until the WebSocket is open
    QHash<QWebSocket *, Client> m_clients;
    struct Departure {
        QString device;
        QDateTime at;
        QString why;
    };
    QList<Departure> m_departures; // the latest few, for describeDevices
    QPointer<QWebSocket> m_promptOrigin; // the phone whose prompt is being sent
    QList<std::pair<QPointer<QWebSocket>, QJsonValue>> m_waitingForAgent; // initialize, until the agent is up
    int m_nextRequestId = 0;
    QPointer<AgentCatalog> m_catalog;

    McpServer *m_tabletServer = nullptr;
    bool m_tabletTools = false;
    bool m_tabletApprovalsElsewhere = true;
    Tablet m_tablet;
    QVariantMap m_tabDevices;
    QList<TabletCall> m_tabletQueue;
    std::optional<TabletCall> m_tabletRunning;
    QTimer m_tabletTimer;
    int m_nextMcpRequest = 0;
    QHash<QString, int> m_tabletCalls; // in each chat's turn, by session id
    // What tabletActivityChanged last told.
    int m_shownTabletCalls = 0;
    QString m_shownTabletCall;
    QSet<QString> m_tabletPermissions; // the tablet approvals waiting, in any tab (permissionId)
    std::optional<Transfer> m_transfer;
    QList<TabletCall> m_fileCalls; // file tool calls waiting for the transfer before them

    QHash<QString, LiveApp> m_apps; // by kind
    QHash<int, AppCall> m_appCalls; // by the mcp/message id
    QHash<QString, McpServer *> m_appServers; // by kind, made when first listed
    QList<HeldOpen> m_heldOpens;

    QFileSystemWatcher *m_todoWatcher = nullptr; // made when a device first reads a list
    QTimer m_todoTimer;
    QSet<QString> m_todoChanged; // folders changed since the timer started
    QHash<QString, QString> m_todoStamps; // each list as last seen (todoStamp)
};
