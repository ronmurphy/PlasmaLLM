#pragma once

#include <QColor>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>
#include <optional>

#include "chatmodel.h"
#include "diagnosticlog.h"
#include "workplaces.h"
#include "noteboard.h"
#include "promptcache.h"
#include "tokenlog.h"

class AgentTestWindow;
class McpServer;
class PhoneHost;
class QProcess;

class JsonRpcPeer;
class CodeMap;
namespace TestRun
{
struct Comparison;
struct Result;
}
namespace Blast
{
struct Report;
}
namespace Lsp
{
class Manager;
struct ServerKind;
}

// An ACP (Agent Client Protocol, v1) client. It spawns an ACP agent such as
// `claude-agent-acp` over stdio, runs one session at a time, and maps the
// session/update stream into a ChatModel plus a few properties for the UI.
//
// The agent runs its own tools (shell commands, file edits). This client
// answers permission requests, serves fs/read_text_file and fs/write_text_file
// for agents that use them (Claude's adapter edits files itself), and renders
// the agent's terminal output.
//
// Saved chats: when the agent supports session/list and session/load, the
// folder's chats are listed (`sessions`) and can be reopened (`loadSession`);
// the agent replays the old conversation into the chat before it answers.
class AgentSession : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    // Full command line, e.g. "claude-agent-acp" or "npx -y @agentclientprotocol/claude-agent-acp".
    Q_PROPERTY(QString command READ command WRITE setCommand NOTIFY commandChanged)
    // Which agent this is, an AgentCatalog id ("claude-acp" for the default):
    // for the devices' tab list and the tab bar. The command starts it.
    Q_PROPERTY(QString agentId READ agentId WRITE setAgentId NOTIFY agentIdChanged)
    // Names this session (its tab) for the devices while it has no chat yet.
    Q_PROPERTY(QString tabId READ tabId CONSTANT)
    // Its pixel person is in the break room (TASKLIST item 31, companion
    // protocol 19): only where it's shown; the agent works on. It comes back
    // by itself when it asks for approval, and when its tab comes to the front.
    Q_PROPERTY(bool onBreak READ onBreak WRITE setOnBreak NOTIFY onBreakChanged)
    // The user's switch for this chat's diagnostic log (the More menu;
    // DiagnosticLog): while it's on, the app writes down what it and the
    // agent exchange, and a summary, in a file on this computer. The agent
    // is told when it's switched on or off. diagnosticLogPath: the log's
    // file while it's on, else the last one's.
    Q_PROPERTY(bool diagnosticLog READ diagnosticLog WRITE setDiagnosticLog NOTIFY diagnosticLogChanged)
    Q_PROPERTY(QString diagnosticLogPath READ diagnosticLogPath NOTIFY diagnosticLogChanged)
    // "KEY=VALUE" per line; '#' starts a comment.
    Q_PROPERTY(QString environment READ environment WRITE setEnvironment NOTIFY environmentChanged)
    Q_PROPERTY(QString workingDirectory READ workingDirectory WRITE setWorkingDirectory NOTIFY workingDirectoryChanged)
    // This chat's project folder (projectFolder(workingDirectory)), empty for home or /.
    Q_PROPERTY(QString projectDir READ currentProjectDir NOTIFY workingDirectoryChanged)

    Q_PROPERTY(Status status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool running READ isRunning NOTIFY statusChanged)
    Q_PROPERTY(bool ready READ isReady NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ isBusy NOTIFY statusChanged)

    Q_PROPERTY(QString agentName READ agentName NOTIFY agentInfoChanged)
    Q_PROPERTY(QString agentVersion READ agentVersion NOTIFY agentInfoChanged)
    Q_PROPERTY(bool supportsImages READ supportsImages NOTIFY agentInfoChanged)
    Q_PROPERTY(bool supportsEmbeddedContext READ supportsEmbeddedContext NOTIFY agentInfoChanged)
    Q_PROPERTY(QVariantList authMethods READ authMethods NOTIFY agentInfoChanged)
    Q_PROPERTY(bool canListSessions READ canListSessions NOTIFY agentInfoChanged)
    Q_PROPERTY(bool canLoadSessions READ canLoadSessions NOTIFY agentInfoChanged)

    Q_PROPERTY(QString sessionId READ sessionId NOTIFY sessionChanged)
    // The agent's wake_me: when it asked to be woken ("" when it didn't),
    // and the terminal ("yours" or "own") whose command the pane watches.
    Q_PROPERTY(QString wakeDescription READ wakeDescription NOTIFY wakeChanged)
    // The agent's suggested switch while it isn't final (ask, compacting,
    // waiting, switching): key, state, agent, target, current, why; {} else.
    Q_PROPERTY(QVariantMap pendingSwitch READ pendingSwitch NOTIFY pendingSwitchChanged)
    Q_PROPERTY(QString wakeTerminal READ wakeTerminal NOTIFY wakeChanged)
    Q_PROPERTY(QString sessionTitle READ sessionTitle NOTIFY sessionChanged)
    // The title the window saved with the tab, which its tab bar shows until
    // the agent or the chat list gives the chat's own: what lists the tabs
    // (phones, the agents' tools) shows it too, through shownTitle().
    Q_PROPERTY(QString savedTitle READ savedTitle WRITE setSavedTitle NOTIFY savedTitleChanged)
    Q_PROPERTY(QVariantList modes READ modes NOTIFY modesChanged)
    Q_PROPERTY(QString currentModeId READ currentModeId NOTIFY modesChanged)
    Q_PROPERTY(QVariantList configOptions READ configOptions NOTIFY configOptionsChanged)
    Q_PROPERTY(QVariantList availableCommands READ availableCommands NOTIFY availableCommandsChanged)
    // Remote Control (the agent's /remote-control command): this chat can be
    // carried on from claude.ai/code or the Claude app. Available when the
    // agent offers the command; on, with its link, once the agent said so.
    Q_PROPERTY(bool remoteControlAvailable READ remoteControlAvailable NOTIFY availableCommandsChanged)
    Q_PROPERTY(bool remoteControl READ remoteControl NOTIFY remoteControlChanged)
    Q_PROPERTY(QString remoteControlUrl READ remoteControlUrl NOTIFY remoteControlChanged)
    // While a switch on or off is on its way.
    Q_PROPERTY(bool remoteControlChanging READ remoteControlChanging NOTIFY remoteControlChanged)
    Q_PROPERTY(QVariantList planEntries READ planEntries NOTIFY planChanged)
    Q_PROPERTY(QString planMarkdown READ planMarkdown NOTIFY planChanged)
    // The plan's name, when it has one (progress tools give one; ACP plans don't).
    Q_PROPERTY(QString planTitle READ planTitle NOTIFY planChanged)
    Q_PROPERTY(QVariantList changedFiles READ changedFiles NOTIFY changedFilesChanged)
    Q_PROPERTY(qint64 contextUsed READ contextUsed NOTIFY usageChanged)
    Q_PROPERTY(qint64 contextSize READ contextSize NOTIFY usageChanged)
    Q_PROPERTY(QString costText READ costText NOTIFY usageChanged)
    // The Claude plan's use, as claude.ai shows it (PlanUsage::values()), in a
    // tab whose agent reports it; empty otherwise.
    Q_PROPERTY(QVariantMap planUsage READ planUsage NOTIFY usageChanged)
    // Compacting earlier (TASKLIST item 33): after a turn, when the context
    // passed compactAt tokens (0: never), the app sends the agent /compact
    // with compactInstructions, if the agent offers the command.
    Q_PROPERTY(int compactAt MEMBER m_compactAt NOTIFY usageChanged)
    Q_PROPERTY(QString compactInstructions MEMBER m_compactInstructions NOTIFY usageChanged)
    // The chat's prompt cache (src/promptcache.h, TASKLIST item 60), from
    // Claude Code's transcript: {coldAt (ms since epoch), ttl (seconds),
    // tokens}; empty when unknown (another agent, no request yet).
    Q_PROPERTY(QVariantMap promptCache READ promptCache NOTIFY promptCacheChanged)
    // Compacting before the cache goes cold: a chat of at least this many
    // tokens, idle until a few minutes before its cache would expire, is
    // compacted while the cache still holds it (0: never). Only with a cache
    // of half an hour or more: a five-minute one would compact at every pause.
    Q_PROPERTY(int compactBeforeCold READ compactBeforeCold WRITE setCompactBeforeCold NOTIFY usageChanged)
    // Where the chat gets compacted, for the context bar: the app's point, or
    // the agent's own (Claude's, from its settings or a compaction seen), or
    // else the whole window (contextSize). compactPointBy: "app", "agent", "".
    Q_PROPERTY(qint64 compactPoint READ compactPoint NOTIFY usageChanged)
    Q_PROPERTY(QString compactPointBy READ compactPointBy NOTIFY usageChanged)
    Q_PROPERTY(int pendingPermissionCount READ pendingPermissionCount NOTIFY pendingPermissionCountChanged)
    // Messages sent while the agent works (TASKLIST item 41): whether its
    // adapter takes them into the running turn (ACP's steering, as Claude's
    // does); otherwise, and for commands, they wait for the turn to end,
    // listed here as {id, text, files} (files: the attachments' names).
    Q_PROPERTY(bool canSteer READ canSteer NOTIFY agentInfoChanged)
    Q_PROPERTY(QVariantList waitingMessages READ waitingMessages NOTIFY waitingChanged)

    // Reopen the folder's last chat when the agent starts or the folder changes.
    Q_PROPERTY(bool resumeLastChat READ resumeLastChat WRITE setResumeLastChat NOTIFY resumeLastChatChanged)
    // The chat to reopen then instead of the folder's last one: a window
    // tab's own chat. Empty for the folder's last chat.
    Q_PROPERTY(QString resumeChatId READ resumeChatId WRITE setResumeChatId NOTIFY resumeChatIdChanged)
    // Tools the app gives the agent (over MCP, when the agent supports HTTP
    // MCP servers): `screenshot` and `read_log`.
    // What `screenshot` with target "window" captures: the app's UI.
    Q_PROPERTY(QQuickItem *screenshotItem READ screenshotItem WRITE setScreenshotItem NOTIFY screenshotItemChanged)
    // In the window: its whole content (the tab bar too), captured while
    // screenshotItem is the tab in front. Null without a window (tests).
    Q_PROPERTY(QQuickItem *screenshotFrame READ screenshotFrame WRITE setScreenshotFrame NOTIFY screenshotItemChanged)
    // Notes between the agents in the window's tabs (note_send, notes_read).
    // Null without tabs (tests).
    Q_PROPERTY(NoteBoard *noteBoard READ noteBoard WRITE setNoteBoard NOTIFY noteBoardChanged)
    // Notes waiting for this agent, for a mark on its tab.
    Q_PROPERTY(int pendingNoteCount READ pendingNoteCount NOTIFY pendingNotesChanged)
    // Phone access, for the agent's devices tool and wake_me's `device`.
    Q_PROPERTY(PhoneHost *phoneHost READ phoneHost WRITE setPhoneHost NOTIFY phoneHostChanged)
    Q_MOC_INCLUDE("phonehost.h")
    // Drawn behind it, since the UI may be partly transparent (the theme's background).
    Q_PROPERTY(QColor screenshotBackground MEMBER m_screenshotBackground NOTIFY screenshotItemChanged)
    // "desktop" (the window and the whole desktop), "window" (only the window) or "off".
    Q_PROPERTY(QString screenshotAccess READ screenshotAccess WRITE setScreenshotAccess NOTIFY screenshotAccessChanged)
    // Token frugal: screenshots reach the agent smaller (1024 px instead of
    // 1568) unless it asks for size "large"; zoom gives the details.
    Q_PROPERTY(bool screenshotFrugal READ screenshotFrugal WRITE setScreenshotFrugal NOTIFY screenshotAccessChanged)
    // Set by an app that can restart itself (the window run from a build):
    // the agent then gets `restart_app`, and
    // appRestartRequested() tells the app when to do it.
    Q_PROPERTY(bool canRestartApp READ canRestartApp WRITE setCanRestartApp NOTIFY canRestartAppChanged)
    // An agent new to the project (each agent, once per folder) gets a short
    // tour of Plasma LLM as its first message: the tools, the other tabs'
    // agents, pixel people. Not in an offscreen (test) window, unless
    // PLASMALLM_WELCOME=1.
    Q_PROPERTY(bool welcomeAgents MEMBER m_welcomeAgents NOTIFY welcomeAgentsChanged)
    // A new chat's first message says how the last chat in its folder ended
    // (lastChatRecap(), the last chat's recap). Off: a new chat starts with
    // nothing of the last one.
    Q_PROPERTY(bool tellLastChat MEMBER m_tellLastChat NOTIFY tellLastChatChanged)
    // The agent may change its pixel person's clothes once a day (get_dressed),
    // and the day's first message from a person reminds it.
    Q_PROPERTY(bool dailyClothes MEMBER m_dailyClothes NOTIFY dailyClothesChanged)
    // blast_radius after each turn that changed code (src/agentblast.cpp):
    // "agent" (the chat shows what may be broken, and the agent hears it),
    // "me" (only the chat shows it) or "off".
    Q_PROPERTY(QString blastRadius MEMBER m_blastRadius NOTIFY blastRadiusChanged)
    // When the agent searches a second time for a code name the code map
    // knows, the map's short answer goes into its turn (src/agentsearchanswer.cpp,
    // TASKLIST item 56); what came of each is kept in SearchAnswers' file.
    Q_PROPERTY(bool searchAnswers MEMBER m_searchAnswers NOTIFY searchAnswersChanged)
    // When the agent looks at one thing a step, over and over in a big chat,
    // a reminder to combine them goes into its turn (src/agentlooks.cpp,
    // TASKLIST item 75).
    Q_PROPERTY(bool lookReminders MEMBER m_remindLooks NOTIFY lookRemindersChanged)
    // Which terminal the agent types in: "ask" (it asks you first), "yours"
    // (your terminal tab, so you see each command) or "own" (a tab of its own).
    // This is the setting for all projects; a project can have its own.
    Q_PROPERTY(QString agentTerminal READ agentTerminal WRITE setAgentTerminal NOTIFY agentTerminalChanged)
    // How many of the processor's threads the language servers (clangd,
    // rust-analyzer) may use: "half" (the default) or "allButOneCore". For
    // the whole app (Lsp::setThreadShare); a change restarts the servers
    // running, so they start again with it on their next question.
    Q_PROPERTY(QString lspThreads READ lspThreads WRITE setLspThreads NOTIFY lspThreadsChanged)
    // The language servers the user switched off in Settings, by id
    // ("clangd", "qmlls", "rust-analyzer", "godot"), separated by commas.
    // One switch per server for the whole app (Lsp::setServerOn); one
    // switched off stops in every folder, and agents get code_map's answer.
    Q_PROPERTY(QString lspServersOff READ lspServersOff WRITE setLspServersOff NOTIFY lspServersOffChanged)
    // Folders (or files) outside the project where agents keep things, such
    // as pictures they generate, separated by ";": `~/…`, absolute, or
    // relative to the project folder. A picture a reply names reaches devices
    // from these too. The user's setting, which agents add to (extra_paths).
    Q_PROPERTY(QString extraAgentPaths READ extraAgentPaths WRITE setExtraAgentPaths NOTIFY extraAgentPathsChanged)
    // This project's own choice ("yours", "own"), or empty: agentTerminal applies.
    Q_PROPERTY(QString projectAgentTerminal READ projectAgentTerminal NOTIFY agentTerminalChanged)
    // What applies here: the project's choice, else agentTerminal.
    Q_PROPERTY(QString effectiveAgentTerminal READ effectiveAgentTerminal NOTIFY agentTerminalChanged)
    // Set by the window when its built-in terminal works (qmltermwidget is
    // installed); the agent gets the terminal tools only then.
    Q_PROPERTY(bool terminalAvailable READ terminalAvailable WRITE setTerminalAvailable NOTIFY terminalAvailableChanged)
    // True while a loaded chat's history is being replayed.
    Q_PROPERTY(bool replaying READ isReplaying NOTIFY replayingChanged)
    // The folder's saved chats, newest first: [{sessionId, title, updatedMs,
    // lastPrompt, openElsewhere, current}].
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY sessionsChanged)
    Q_PROPERTY(bool sessionsLoading READ sessionsLoading NOTIFY sessionsChanged)
    // Bookmarked session ids for the current folder, most recent first.
    Q_PROPERTY(QStringList bookmarks READ bookmarks NOTIFY bookmarksChanged)

    Q_PROPERTY(ChatModel *chat READ chat CONSTANT)
    Q_PROPERTY(QString log READ log NOTIFY logChanged)
    // What the agent is doing (one word, its tool, and in words) and how its
    // pixel person looks, for the strip of pixel people (src/agentactivity.cpp).
    Q_PROPERTY(QString activity READ activity NOTIFY activityChanged)
    Q_PROPERTY(QString activityDetail READ activityDetail NOTIFY activityChanged)
    Q_PROPERTY(QString activityText READ activityText NOTIFY activityChanged)
    Q_PROPERTY(QVariantMap pixelLook READ pixelLook NOTIFY pixelLookChanged)

public:
    enum Status {
        Stopped,
        Starting,
        Initializing,
        AuthRequired,
        CreatingSession,
        Ready,
        Prompting,
        Error,
    };
    Q_ENUM(Status)

    explicit AgentSession(QObject *parent = nullptr);
    ~AgentSession() override;

    QString command() const
    {
        return m_command;
    }
    void setCommand(const QString &command);
    QString agentId() const
    {
        return m_agentId;
    }
    void setAgentId(const QString &id);
    QString tabId() const
    {
        return m_tabId;
    }
    bool onBreak() const
    {
        return m_onBreak;
    }
    void setOnBreak(bool onBreak);
    bool diagnosticLog() const
    {
        return m_diagnostics != nullptr;
    }
    void setDiagnosticLog(bool on);
    QString diagnosticLogPath() const
    {
        return m_diagnosticLogPath;
    }
    // A program as start() finds it (PATH, then the places user-level
    // package managers use), or empty.
    static QString findProgram(const QString &program);
    // Whether this chat got the tablet's MCP server as it started or loaded
    // (an agent without HTTP MCP servers doesn't).
    bool tabletListed() const
    {
        return m_tabletListed;
    }
    // Version 34: the apps whose MCP servers this chat listed as it started
    // (their kinds), from phone access.
    QStringList appsListed() const
    {
        return m_appsListed;
    }
    QString environment() const
    {
        return m_environment;
    }
    void setEnvironment(const QString &environment);
    QString workingDirectory() const
    {
        return m_workingDirectory;
    }
    QString currentProjectDir() const
    {
        return projectFolder(m_workingDirectory);
    }
    void setWorkingDirectory(const QString &directory);

    Status status() const
    {
        return m_status;
    }
    QString statusMessage() const
    {
        return m_statusMessage;
    }
    bool isRunning() const;
    bool isReady() const
    {
        return m_status == Ready;
    }
    bool isBusy() const
    {
        return m_status == Prompting;
    }

    QVariantMap promptCache() const;
    int compactBeforeCold() const
    {
        return m_compactBeforeCold;
    }
    void setCompactBeforeCold(int tokens);
    QString agentName() const
    {
        return m_agentName;
    }
    QString agentVersion() const
    {
        return m_agentVersion;
    }
    bool supportsImages() const
    {
        return m_supportsImages;
    }
    bool supportsEmbeddedContext() const
    {
        return m_supportsEmbeddedContext;
    }
    QVariantList authMethods() const
    {
        return m_authMethods;
    }
    bool canListSessions() const
    {
        return m_canListSessions;
    }
    bool canLoadSessions() const
    {
        return m_canLoadSessions;
    }

    QString sessionId() const
    {
        return m_sessionId;
    }
    QString sessionTitle() const
    {
        return m_sessionTitle;
    }
    QString savedTitle() const
    {
        return m_savedTitle;
    }
    void setSavedTitle(const QString &title)
    {
        if (title != m_savedTitle) {
            m_savedTitle = title;
            Q_EMIT savedTitleChanged();
        }
    }
    // The chat's title, else the one saved with the tab, as the tab bar shows.
    QString shownTitle() const
    {
        return m_sessionTitle.isEmpty() ? m_savedTitle : m_sessionTitle;
    }
    QVariantList modes() const
    {
        return m_modes;
    }
    QString currentModeId() const
    {
        return m_currentModeId;
    }
    QVariantList configOptions() const
    {
        return m_configOptions;
    }
    QVariantList availableCommands() const
    {
        return m_availableCommands;
    }
    bool remoteControlAvailable() const;
    bool remoteControl() const
    {
        return m_remoteControl;
    }
    QString remoteControlUrl() const
    {
        return m_remoteControlUrl;
    }
    bool remoteControlChanging() const
    {
        return m_remoteControlCommand != 0;
    }
    QVariantList planEntries() const
    {
        return m_planEntries;
    }
    QString planTitle() const
    {
        return m_planTitle;
    }
    QString planMarkdown() const
    {
        return m_planMarkdown;
    }
    QVariantList changedFiles() const;
    qint64 contextUsed() const
    {
        return m_contextUsed;
    }
    qint64 contextSize() const
    {
        return m_contextSize;
    }
    QString costText() const
    {
        return m_costText;
    }
    QVariantMap planUsage() const;
    qint64 compactPoint() const;
    QString compactPointBy() const;
    int pendingPermissionCount() const
    {
        return int(m_pendingPermissions.size());
    }
    ChatModel *chat() const
    {
        return m_chat;
    }
    QString log() const;

    bool resumeLastChat() const
    {
        return m_resumeLastChat;
    }
    void setResumeLastChat(bool resume);
    QString resumeChatId() const
    {
        return m_resumeChatId;
    }
    void setResumeChatId(const QString &sessionId);
    QQuickItem *screenshotItem() const
    {
        return m_screenshotItem;
    }
    void setScreenshotItem(QQuickItem *item);
    QQuickItem *screenshotFrame() const
    {
        return m_screenshotFrame;
    }
    void setScreenshotFrame(QQuickItem *item);
    NoteBoard *noteBoard() const
    {
        return m_noteBoard;
    }
    void setNoteBoard(NoteBoard *board);
    int pendingNoteCount() const;
    PhoneHost *phoneHost() const;
    void setPhoneHost(PhoneHost *host);
    QString screenshotAccess() const
    {
        return m_screenshotAccess;
    }
    void setScreenshotAccess(const QString &access);
    bool screenshotFrugal() const
    {
        return m_screenshotFrugal;
    }
    void setScreenshotFrugal(bool frugal);
    bool canRestartApp() const
    {
        return m_canRestartApp;
    }
    void setCanRestartApp(bool can);
    QString agentTerminal() const
    {
        return m_agentTerminal;
    }
    void setAgentTerminal(const QString &choice);
    QString lspThreads() const
    {
        return m_lspThreads;
    }
    void setLspThreads(const QString &choice);
    QString lspServersOff() const
    {
        return m_lspServersOff;
    }
    void setLspServersOff(const QString &ids);
    QString extraAgentPaths() const
    {
        return m_extraAgentPaths;
    }
    void setExtraAgentPaths(const QString &paths);
    QString projectAgentTerminal() const;
    QString effectiveAgentTerminal() const;
    bool terminalAvailable() const
    {
        return m_terminalAvailable;
    }
    void setTerminalAvailable(bool available);
    bool isReplaying() const
    {
        return m_replaying;
    }
    QVariantList sessions() const
    {
        return m_sessions;
    }
    bool sessionsLoading() const
    {
        return m_sessionsLoading;
    }
    QStringList bookmarks() const;

    // For a second screen (the phone host, phonehost.*): the agent's own
    // messages, so a phone can show the chat open here and take part in it.
    bool isInitialized() const
    {
        return m_initialized;
    }
    QString currentCwd() const
    {
        return effectiveCwd();
    }
    // What the agent answered to initialize.
    QJsonObject agentInitializeResult() const
    {
        return m_initializeResult;
    }
    // The open chat's modes and options, as session/new and session/load return them.
    QJsonObject sessionSetupJson() const;
    // The open chat's session/update notifications (live and replayed, with
    // the prompts sent as user_message_chunk), oldest first.
    QJsonArray sessionLog() const
    {
        return m_sessionLog;
    }
    // Where sessionLog() starts in the chat's record: entries dropped from a
    // very long chat's front, and a number that changes when it starts anew
    // (another chat), so devices' history cursors stay right.
    qint64 sessionLogDropped() const
    {
        return m_sessionLogDropped;
    }
    int sessionLogGeneration() const
    {
        return m_sessionLogGeneration;
    }
    // The permission requests waiting for an answer: key -> the agent's params.
    QHash<QString, QJsonObject> pendingPermissionRequests() const
    {
        return m_permissionParams;
    }
    // A line in the log (the Log tab and read_log), e.g. from the phone host.
    void logNote(const QString &line)
    {
        appendLog(line);
    }
    // The next new chat here was asked for by a device (companion protocol
    // 32): `device` names it in a line in the chat, and `journalEntries`
    // (1-3, 0 for the usual) is how many of this tab's journal entries go
    // back to that chat, now and after its compactions.
    void setNextChatFromDevice(const QString &device, int journalEntries)
    {
        m_nextChatDevice = device;
        m_nextChatJournalEntries = journalEntries;
    }
    // A prompt from a phone: shown here like one typed here, and sent.
    // Returns an error message, or empty.
    // `reason` (if given) gets a short code for why it was refused:
    // "invalid_params", "sign_in_needed", "busy" or "no_chat".
    QString sendPromptBlocks(const QJsonArray &blocks, QString *reason = nullptr);
    // Passes a request to the agent as it is (e.g. session/list).
    void forwardRequest(const QString &method,
                        const QJsonObject &params,
                        std::function<void(const QJsonValue &)> onResult,
                        std::function<void(int, const QString &)> onError);
    // setConfigOption, telling `done` the agent's options afterwards, or an error.
    // `remember`: kept for the next chats with this agent in this folder, as a
    // pick in the menu is (not a switch the agent suggested).
    void changeConfigOption(const QString &configId,
                            const QVariant &value,
                            std::function<void(const QJsonArray &, const QString &)> done,
                            bool remember = true);

    Q_INVOKABLE void start();
    // The agent can't start, and why (an agent Plasma LLM can't install).
    Q_INVOKABLE void showProblem(const QString &message);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void restart();
    // Starts a fresh conversation (same agent process when possible).
    Q_INVOKABLE void newSession();
    // After an error or sign-in: start the agent or create a session, keeping the chat.
    Q_INVOKABLE void retry();
    // Text plus local file paths (or file:// URLs). Queued if the agent is still starting.
    // While the agent works, the message goes into its turn, or waits for
    // the turn to end (see canSteer).
    Q_INVOKABLE bool sendPrompt(const QString &text, const QStringList &attachments = {});
    // A message waiting for the turn to end, by its id: taken back into the
    // message box (waitingTakenBack), or dropped.
    Q_INVOKABLE void takeBackWaiting(const QString &id);
    Q_INVOKABLE void dropWaiting(const QString &id);
    // A device's message while the agent works (companion protocol 23):
    // `done` gets "injected" (into the turn), "waiting" (for its end) or
    // "started" (the turn had ended: it went as a prompt of its own). Only
    // during a turn; false (and `done` isn't called) otherwise.
    bool sendBlocksDuringTurn(const QJsonArray &blocks, std::function<void(const QString &outcome)> done);
    // The user's message to every tab's agent ("/all message") or to the tabs
    // it names ("/msg plasmaLLM DroidACP message"), as their own message: now
    // to those that can take it, when its turn ends to each one working.
    struct TabsMessage {
        QStringList now; // the tabs that got it
        QStringList later; // the working ones, which get it when their turn ends
        QString said; // what this chat says of it
        QString error; // why nothing was sent
        bool badName = false; // the error is a name that is no tab's, or none
    };
    static bool isTabsCommand(const QString &text);
    TabsMessage sendToTabsCommand(const QString &text, const QStringList &attachments = {});
    // The message box's: the chat says why none got it (who did, either way). False
    // when nothing was sent (the box keeps the text).
    Q_INVOKABLE bool sendToTabs(const QString &text, const QStringList &attachments = {});
    // The tabs' names for /msg, as {name, working, look, tabId}, in the tabs' order.
    Q_INVOKABLE QVariantList tabsToMessage() const;
    // How such a message reaches each agent; the chat shows the mark
    // (MessageDelegate.qml) instead of these words. No names: every tab.
    static QString tabsText(const QStringList &names, const QString &text);
    // Who a user message with such words was sent to, for devices
    // (`_meta.plasmallm.to`): {all: true} or {tabs: [...]}, else empty.
    static QJsonObject tabsMark(const QJsonObject &content);
    // `update`, a user_message_chunk, with that mark when it has one.
    static QJsonObject withTabsMark(const QJsonObject &update);
    // A message the app sends by itself, not typed by a person (the one after
    // restart_app). Devices are told so, e.g. so that it never counts as the
    // user going on after a Stop.
    Q_INVOKABLE bool sendAppPrompt(const QString &text);
    // A message from Plasma LLM that can't wait for the turn to end (the
    // scheduled restart's warnings). An agent at work gets it in the middle of
    // its turn when its adapter takes that (ACP's steering), else when the
    // turn ends; an idle one now, as a new turn, unless `startTurn` is false.
    // Returns "now", "steered", "later", or "" when it wasn't sent (no chat,
    // sign-in needed, or idle with startTurn false).
    Q_INVOKABLE QString sendUrgent(const QString &text, bool startTurn = true);
    // Plasma LLM is about to quit for the scheduled restart: stops a running
    // turn, and starts no new one (wakes, notes, messages kept for later).
    // True when a turn was running.
    Q_INVOKABLE bool prepareToQuit();
    // The message box's /restart (in the window): see adminRestartRequested.
    Q_INVOKABLE void requestAdminRestart(const QString &what)
    {
        Q_EMIT adminRestartRequested(what);
    }
    // Whether the latest turn was started by the app itself (wake_me, the
    // message after restart_app), not by a person on the computer or a device.
    Q_INVOKABLE bool turnStartedByApp() const
    {
        return m_turnByApp;
    }
    // Whether it was started by a note from another agent: such a turn is the
    // agents' own, so it doesn't notify the user or mark the tab.
    Q_INVOKABLE bool turnStartedByNote() const
    {
        return m_turnByNote;
    }
    // Turns Remote Control on or off; false (nothing sent) unless the agent
    // is ready: the agent refuses it during a turn.
    Q_INVOKABLE bool setRemoteControl(bool on);
    Q_INVOKABLE void cancel();

    // What the agent is doing now, for the devices' pixel people (companion
    // protocol 9, src/agentactivity.cpp): one word from a fixed list (see
    // docs/companion-protocol.md) and the running tool's title, or "".
    QString activity() const;
    QString activityDetail() const;
    // What's wrong with the app's own tools as offered now (agenttoolrules.cpp):
    // a tool in no group, a readOnlyHint at odds with its group, or text the
    // agent reads naming a tool it can't call. Empty when all is well.
    Q_INVOKABLE QStringList toolProblems() const;
    // A tool's group ("read", "seen" or "asks"), empty for one in none.
    Q_INVOKABLE static QString toolGroup(const QString &tool);
    // The app's own tool a tool call is for ("code_map"), or empty.
    Q_INVOKABLE static QString appToolOf(const QJsonObject &toolCall);
    // The agent's own name and title (initialize's agentInfo), and the
    // display name of its model option's current choice ("" without one).
    QString agentInfoName() const
    {
        return m_agentInfoName;
    }
    QString agentInfoTitle() const
    {
        return m_agentInfoTitle;
    }
    QString modelName() const;
    // Whose pixel person this is (src/pixelpeople.cpp): the agent's own name
    // from agentInfo, which stays the same across its versions.
    QString pixelPersonAgent() const
    {
        return m_agentInfoName.isEmpty() ? m_agentName : m_agentInfoName;
    }
    // What it chose for this project, or {}.
    QJsonObject pixelPerson() const;
    // The activity in words ("reading files"), and the look DroidACP draws for
    // this tab: the agent's choice over a default for its folder, with
    // `agent` (whose bar), `name` (the folder's) and `agentLabel` ("Claude").
    QString activityText() const;
    QVariantMap pixelLook() const;
    Q_INVOKABLE void respondPermission(const QString &requestKey, const QString &optionId);
    // This project's terminal choice: "yours", "own", or "" to follow the setting.
    Q_INVOKABLE void setProjectAgentTerminal(const QString &choice);
    // The terminal pane's answer to terminalToolCalled.
    Q_INVOKABLE void replyTerminalTool(int callId, const QString &text, bool isError);
    // What the user has selected, for the agent's get_selection. `where` is
    // "viewer" or "terminal:<tab>"; an empty `text` clears that one. `details`:
    // the viewer's `path`, `startLine` and `endLine` (with no text: `path`
    // and `cursorLine`); the terminal's `title` and `folder`.
    Q_INVOKABLE void noteSelection(const QString &where, const QString &text, const QVariantMap &details = {});
    // A blast_radius card's "Not a problem" (or its Undo): the finding, by
    // its Blast::Finding::key, isn't shown or told again in this project.
    Q_INVOKABLE void blastNotAProblem(const QString &key, bool notAProblem);
    // The Stop on run_tests' card.
    Q_INVOKABLE void stopTests();
    // A chat's own project folder (never home or /), or empty: where
    // "Not a problem" is kept, and the code map and language servers read.
    static QString projectFolder(const QString &workingDirectory);
    QString wakeDescription() const;
    QString wakeTerminal() const;
    // The user's buttons for a waiting wake_me.
    Q_INVOKABLE void wakeNow();
    Q_INVOKABLE void cancelWake();
    // The terminal pane's side of wake_me "terminal": a command is running
    // in `title`, now watched (else the pane answers with replyTerminalTool);
    // then, once it has finished, the tab as terminal_read describes it.
    Q_INVOKABLE void terminalWakeStarted(int callId, const QString &title);
    Q_INVOKABLE void terminalWakeFinished(const QString &title, const QString &tab);
    Q_INVOKABLE void setMode(const QString &modeId);
    Q_INVOKABLE void setConfigOption(const QString &configId, const QVariant &value);
    // The user's answer to the agent's suggested switch (TASKLIST item 68,
    // src/agentswitch.cpp), from the card in the chat or a device: "now"
    // (compact, then switch), "later" (at the next compaction), "keep".
    // False when the card no longer takes that answer (devices: not_pending).
    Q_INVOKABLE bool answerModelSwitch(const QString &key, const QString &choice);
    QVariantMap pendingSwitch() const;
    Q_INVOKABLE void authenticate(const QString &methodId);
    // Runs a "terminal" auth method in a terminal emulator (e.g. Claude login).
    Q_INVOKABLE bool runTerminalLogin(const QString &methodId);
    Q_INVOKABLE void clearLog();

    // The chat to show for the current folder: its last chat when
    // `resumeLastChat` is on and the agent can load it, else a new one.
    Q_INVOKABLE void startChat();
    // Reopens a saved chat; the agent replays it into the chat first.
    Q_INVOKABLE void loadSession(const QString &sessionId);
    // Another Claude running that chat (in a terminal, say; livesessions.h):
    // {name, status, busy, tmuxWindow, remoteControl, describe}, or empty.
    Q_INVOKABLE QVariantMap openElsewhere(const QString &sessionId) const;
    // Whether openElsewhere() can tell at all on this system.
    Q_INVOKABLE bool canSeeOtherClaudes() const;
    // Ends the other Claude running that chat (only while it's idle), then
    // opens the chat here; says so in the chat when it can't.
    Q_INVOKABLE void takeOverSession(const QString &sessionId);
    // The agent's process, whose own Claudes aren't "elsewhere".
    qint64 agentProcessId() const;
    // Asks the agent for the folder's saved chats (updates `sessions`).
    Q_INVOKABLE void refreshSessions();
    Q_INVOKABLE void toggleBookmark(const QString &sessionId);

    // The Journal side tab: the newest `limit` entries of this project (or
    // every project) with every word of `query`, and how many match:
    // {entries: [{project, day, time, source, chatId, text, file, line}], found}.
    Q_INVOKABLE QVariantMap journalEntries(const QString &query, bool all, int limit);
    // This project's journal folder (made by the first entry).
    Q_INVOKABLE QString journalFolder();
    // The journal's pinned notes (TASKLIST item 64): {pins: [{number, ticked,
    // day, time, source, chatId, text, file, line}], tickedChars, maxTickedChars,
    // maxPinChars, file}.
    Q_INVOKABLE QVariantMap journalPins();
    // The user's own changes to them, from the Journal tab: "" when done, else why not.
    Q_INVOKABLE QString setJournalPinTicked(int number, bool ticked);
    Q_INVOKABLE QString removeJournalPin(int number);
    Q_INVOKABLE QString addJournalPin(const QString &text);

Q_SIGNALS:
    // A journal changed (an entry written in any tab, or its files on disk).
    void journalChanged();
    void commandChanged();
    void agentIdChanged();
    void welcomeAgentsChanged();
    void tellLastChatChanged();
    void dailyClothesChanged();
    void blastRadiusChanged();
    void searchAnswersChanged();
    void lookRemindersChanged();
    // blast_radius's card for devices (companion protocol 24): the
    // _plasmallm/blast notification's params, also kept in sessionLog() at
    // its place. And a finding marked as not a problem (or taken back) in
    // `folder`, from the window or a device.
    void blastCardAdded(const QJsonObject &params);
    // _plasmallm/model_switch's params (version 30): the agent's suggested
    // switch, when its card is added and when its state changes; kept in
    // sessionLog() at its place with its latest state.
    void switchCardChanged(const QJsonObject &params);
    void pendingSwitchChanged();
    void blastMarked(const QString &folder, const QString &key, bool notAProblem);
    void environmentChanged();
    void workingDirectoryChanged();
    void statusChanged();
    void agentInfoChanged();
    void sessionChanged();
    void savedTitleChanged();
    void promptCacheChanged();
    void modesChanged();
    void configOptionsChanged();
    void availableCommandsChanged();
    void planChanged();
    void changedFilesChanged();
    void usageChanged();
    void pendingPermissionCountChanged();
    void logChanged();
    void resumeLastChatChanged();
    void resumeChatIdChanged();
    void screenshotItemChanged();
    void noteBoardChanged();
    void pendingNotesChanged();
    void phoneHostChanged();
    void screenshotAccessChanged();
    void canRestartAppChanged();
    void agentTerminalChanged();
    void lspThreadsChanged();
    void lspServersOffChanged();
    void terminalAvailableChanged();
    // The agent saved the user's terminal choice for all projects: the app
    // stores it as the agentTerminal setting.
    void agentTerminalChosen(const QString &choice);
    void extraAgentPathsChanged();
    // An agent changed the extra paths (extra_paths): the app saves them as
    // the extraAgentPaths setting, which every tab's agent shares.
    void extraAgentPathsChosen(const QString &paths);
    // A terminal tool call for the terminal pane to carry out, answered with
    // replyTerminalTool(). `tool` is "read" or "send"; `arguments` has
    // `terminal` ("yours" or "own"), `lines`, and for "send" `text` and
    // `waitSeconds`.
    void terminalToolCalled(int callId, const QString &tool, const QVariantMap &arguments);
    void wakeChanged();
    // activity() or activityDetail() changed.
    void activityChanged();
    void onBreakChanged();
    void diagnosticLogChanged();
    void pixelLookChanged();
    // The agent's show: open the side panel at `tab` ("files", "viewer", …);
    // with `path`, reveal that folder (files) or open that file (viewer),
    // highlighting `line` to `endLine` when they are above 0.
    void showRequested(const QVariantMap &what);
    // The agent's restart_app: quit, start again and reopen `sessionId` in
    // `workingDirectory` (its turn has ended, so the chat is saved).
    void appRestartRequested(const QString &sessionId, const QString &workingDirectory);
    // /restart typed in the message box: `what` is "" (in 5 minutes), a
    // number of minutes, "now" or "cancel". The window's AdminRestart does it.
    void adminRestartRequested(const QString &what);
    // The agent is about to capture the desktop in `captureInMs`: the app
    // shows a brief notice (visible), and hides it (!visible) half a second
    // before the capture, so the notice isn't in the picture.
    void desktopScreenshotNotice(bool visible, int captureInMs);
    void replayingChanged();
    void sessionsChanged();
    void bookmarksChanged();

    void permissionRequested(const QString &requestKey, const QString &title);
    void turnFinished(const QString &stopReason);
    void remoteControlChanged();
    // The agent turned Remote Control on or off (asked here or typed), so a
    // window can turn it on again after a restart.
    void remoteControlSwitched(bool on);
    // A turn this app didn't send began: a message from the Claude app over
    // Remote Control (turnStartedByApp() false), or one Claude started on its
    // own, e.g. after a background task (true). Ends with turnFinished.
    void remoteTurnStarted();
    // Stop was pressed (here or on a device); turnFinished follows once the
    // agent has stopped.
    void cancelRequested();
    void waitingChanged();
    // takeBackWaiting's message, for the message box.
    void waitingTakenBack(const QString &text, const QStringList &attachments);

    // For the phone host. Every session/update of the open chat as it arrives:
    void agentUpdate(const QJsonObject &params);
    // A prompt went to the agent (typed here or from a phone), with the id its
    // user_message_chunks carry:
    void promptSent(const QJsonArray &blocks, const QString &messageId);
    // The agent asks for permission (its params), and that request was answered or dropped:
    void permissionAsked(const QString &requestKey, const QJsonObject &params);
    void permissionSettled(const QString &requestKey);
    // A chat was opened or created and is ready:
    void chatReady();
    // A file was written or edited by the agent (refresh viewers).
    void fileChanged(const QString &path);

private:
    struct ChangedFile {
        QString path;
        int added = 0;
        int removed = 0;
        int edits = 0;
    };
    struct DiffInfo {
        QString path;
        int added = 0;
        int removed = 0;
    };
    struct TerminalState {
        QString output;
        int exitCode = -1;
        bool exited = false;
    };
    // A prompt typed before the session was ready, sent once it is.
    struct QueuedPrompt {
        QJsonArray blocks;
        QString text;
        QVariantList display;
        bool shown = true; // already in the chat
        bool byApp = false; // sent by the app itself, not typed (see sendAppPrompt)
    };

    void setStatus(Status status, const QString &message = QString());
    void resetSessionState();
    void initialize();
    // Creates the session: loads `m_pendingLoadId` or the folder's last chat
    // when asked to, else starts a new one.
    void createSession();
    void createNewSession();
    // The `_meta` a chat starts or reopens with (Claude's options).
    void addSessionMeta(QJsonObject &params) const;
    void loadStoredSession(const QString &sessionId, bool automatic);
    // session/resume, with the history from Claude's transcript (TASKLIST item 73).
    bool opensWithoutReplay() const;
    void showTranscriptHistory(const QString &sessionId, const QString &cwd);
    void applySessionSetup(const QJsonObject &result);
    // Sets the options the user picked for this agent in this folder
    // (ChatMemory::agentOptions) on a new or reopened chat, one at a time,
    // then calls `then`; skips any the agent no longer offers.
    void applySavedOptions(const QString &sessionId, const QStringList &tried, std::function<void()> then);
    void sessionBecameReady();
    void fetchSessionPage(int generation, const QString &cursor, QVariantList collected, int pages);
    void finishSessionList(int generation, const QVariantList &collected);
    void setReplaying(bool replaying);
    QJsonObject systemPromptParam() const;
    QString systemPromptText() const;
public:
    // A chat's title from the agent, without the app's first-message instructions.
    static QString cleanChatTitle(const QString &title);
    // Whether two folder paths refer to the same directory (resolving symlinks
    // when both exist).
    static bool sameFolder(const QString &a, const QString &b);
    // The tools folder every agent shares (scripts worth using again, listed
    // in its INDEX.md), and making it with its index when it's missing.
    static QString sharedToolsPath();
    static void ensureSharedTools();
private:
    QString inChatInstructionsText() const;
    QString firstMessageInstructions(const QJsonArray &blocks) const;
    QString instructionsAfterCompaction(const QJsonArray &blocks) const;
    static QString everyAgentInstructionsPath();
    // The session's folder (home when the configured one is missing).
    QString effectiveCwd() const;
    // `quiet`: not shown as the user's message, here or on devices (the
    // Remote Control switch's command).
    // `relay`: what the chat's record and devices get of it, when not all
    // of `blocks` (some went to them already, as messages into a turn).
    void dispatchPrompt(const QJsonArray &blocks, bool byApp = false, bool quiet = false, const std::optional<QJsonArray> &relay = std::nullopt);
    // A message sent while the agent works (sendPrompt, sendBlocksDuringTurn).
    struct Waiting {
        QString id;
        QJsonArray blocks;
        QString text;
        QStringList attachments; // the files, to take it back
        QVariantList display; // as the chat shows them
        bool fromDevice = false; // its blocks are shown as a device's are
        bool relayed = false; // the chat's record and devices have it
        QString sessionId; // the chat it was sent in
    };
    void steer(const Waiting &message, std::function<void(const QString &)> done);
    void keepWaiting(Waiting message);
    void deliverWaiting();
    // The chat's record and devices get it, marked as sent into the turn.
    void relaySteered(const Waiting &message);
    void finishRemoteControlCommand(bool answered);
    bool isPromptEcho(const QJsonObject &block) const;
    void beginRemoteTurn(bool fromPerson);
    void endRemoteTurn(const QString &stopReason);
    void clearRemoteState();
    bool sendPromptAs(const QString &text, const QStringList &attachments, bool byApp);
    QJsonArray buildPromptBlocks(const QString &text, const QStringList &attachments, QVariantList *displayAttachments) const;

    void handleRequest(const QJsonValue &id, const QString &method, const QJsonObject &params);
    void handleNotification(const QString &method, const QJsonObject &params);
    void handleSessionUpdate(const QJsonObject &update);
    void handlePermissionRequest(const QJsonValue &id, const QJsonObject &params);
    void handleReadTextFile(const QJsonValue &id, const QJsonObject &params);
    void handleWriteTextFile(const QJsonValue &id, const QJsonObject &params);
    void handleProcessExit(int exitCode, bool crashed);

    // `remote`, `messageId`: see ChatModel::appendStreamText.
    void appendContentChunk(const QString &kind, const QJsonObject &block, bool remote = false, const QString &messageId = {});
    void applyToolCall(const QJsonObject &update, bool isNew);
    QVariantList convertToolContent(const QJsonArray &content, QList<DiffInfo> *diffs);
    QVariantMap convertContentBlock(const QJsonObject &block);
    void processTerminalMeta(const QJsonObject &meta);
    void setConfigOptionsFromJson(const QJsonArray &options);
    // Keeps the open chat's updates for a phone that joins later (see sessionLog()).
    void recordUpdate(const QJsonObject &params);
    // Pictures for devices that a reply or a tool points to on the laptop
    // (companion protocol 18, TASKLIST item 32): a tool's links to image
    // files and Claude's SendUserFile get the pictures in their content; the
    // image files a reply names come after it as image chunks. Devices can't
    // open laptop paths; the window shows these itself.
    QJsonObject withLinkedImages(const QJsonObject &params);
    void collectNamedImages(const QJsonObject &update);
    void flushNamedImages();
    void resetDeviceImages();
    void setPlanEntriesFromJson(const QJsonArray &entries);
    // A call to a progress tool (a "progress bar" mod's, e.g. godot-progress):
    // its title, steps and how many are done become the plan.
    void applyProgressCall(const QJsonObject &input);
    void recordChange(const DiffInfo &diff);
    void cancelPendingPermissions(const QString &outcome);
    QString saveImage(const QString &base64, const QString &mimeType) const;
    // The app's MCP server for session/new and session/load (empty when the
    // agent can't use one).
    QJsonArray clientMcpServers();
    void updateAgentTools();
    // The tool server's instructions, naming only the tools offered. `brief`:
    // the shorter wording for the in-chat block (agents without systemPrompt).
    static QString toolInstructions(const QJsonArray &tools, bool brief = false);
    // Current permission mode id from configOptions ("mode") or legacy modes.
    QString effectiveModeId() const;
    // Sets the permission mode's value in the raw config options (and what is
    // built from them), so effectiveModeId() follows a change made or seen here.
    void setModeOptionValue(const QString &modeId);
    // {server, tool} if `toolCall` belongs to one of this session's own MCP
    // servers (plasmallm, tablet, or a listed device app), else empty.
    std::pair<QString, QString> ownMcpToolOf(const QJsonObject &toolCall) const;
    // Whether an escalated MCP call is auto-allowed in agent `auto` mode
    // (agents without allow_always only; restart_app and user's terminal ask).
    bool autoAllowedInAutoMode(const QJsonObject &toolCall, QString *serverOut = nullptr) const;
    void handleToolCall(int callId, const QString &tool, const QJsonObject &arguments);
    void replyScreenshot(int callId, const QImage &image, const QString &error, const QString &target, int maxSide);
    // The agent's test window (ui_* tools, agenttestwindow.h): offered when the
    // chat is on Plasma LLM's own source folder.
    bool offersUiTools() const;
    void uiTool(int callId, const QString &tool, const QJsonObject &arguments);
    void replyZoom(int callId, const QString &target, const QJsonObject &zoom);
    void restartAppTool(int callId, const QJsonObject &arguments);
    void terminalTool(int callId, const QString &tool, const QJsonObject &arguments);
    void showTool(int callId, const QJsonObject &arguments);
    void chatSearchProject(int callId, const QJsonObject &arguments);
    QString lastChatRecap();
    // The project journal (src/journal.h): journal_write and journal_read.
    bool journalOffered() const;
    QString journalTab() const;
    void journalTool(int callId, const QString &tool, const QJsonObject &arguments);
    // A warning was delivered: the context's asks for an entry, remembered
    // until journal_write (the plan's asks too, but isn't reminded of: a
    // reminder turn would spend what's left of the plan).
    void journalAsked(const QStringList &parts);
    // One reminder when the turn ends without the entry; true when sent.
    bool remindJournal();
    // This tab's agent's last entries (oldest first), and another tab's newest
    // when newer (for a new chat: always); "" when there's nothing to give.
    // After a compaction, only those written since the last hand-back, or just
    // the newest. `count`: its own entries; `newest`: the newest's day and time.
    QString journalForTab(bool forNewChat, int *count = nullptr, QString *newest = nullptr);
    // How many entries this chat wrote since it was last handed its own; -1
    // when not known. Kept over a restart, for the folder's last such chat.
    int journalSince() const;
    void setJournalSince(int entries);
    // After a compaction: a line in the chat when Claude brought many tokens
    // of skill texts back, once a chat unless they grow as much again.
    void tellSkillTexts();
    // The project's ticked pinned notes with a line saying what they are, or
    // ""; `count`: how many.
    QString pinnedForChat(int *count = nullptr);
    // Those alone, as a reminder block for a new chat's first message, when
    // the last chat isn't told of (Settings); or "".
    QString pinsForNewChat();
    // This tab's last entries, after a compaction, as a reminder block; or "".
    QString journalBack();
    // The entries back into the turn Claude compacted by itself in (steering).
    void steerJournalBack();
    // A switch of model and effort the agent suggests with compact_after_turn
    // (TASKLIST item 68, src/agentswitch.cpp): asked on a card, done after the
    // next compaction, before the next prompt.
    void suggestModelSwitch(int callId, const QJsonObject &arguments);
    void compactionSeen();
    void finishPlainCompaction(const QString &by, qint64 before, qint64 after, qint64 durationMs);
    void runModelSwitch();
    void finishModelSwitch(const QString &outcome, bool switched);
    void setSwitchCard(const QString &state, const QString &outcome = {});
    void publishSwitchCard(bool add = false);
    // Kept with the chat until it's done, kept or replaced, so a restart or
    // another chat in between doesn't lose it.
    void saveModelSwitch();
    void restoreModelSwitch();
    QString switchTarget() const;
    // One line about journal_write, once, for an agent toured before the
    // journal existed; or "". Its ChatMemory key (per agent and folder).
    QString journalNews();
    QString journalNewsKey() const;
    QString journalStart();
    void extraPathsTool(int callId, const QJsonObject &arguments);
    // code_map: what the project's code defines where and who uses it (src/codemap/).
    void codeMapTool(int callId, const QJsonObject &arguments);
    // go_to_definition, find_references and find_implementations, asked of
    // a language server (src/lsp/, docs/lsp-tools.md).
    void lspTool(int callId, const QString &tool, const QJsonObject &arguments);
    // The language servers this chat's agent may use: reachable here and
    // switched on.
    QList<const Lsp::ServerKind *> offeredLspServers() const;
    // find_implementations: one of those answers it (clangd, rust-analyzer).
    bool offersImplementations() const;
    // This folder's manager, shared with other tabs on it; null without a
    // project folder.
    Lsp::Manager *lspManager(const QString &root);
    // Where the agent works, for the tab's folder as it is now.
    WorkPlaces &workPlaces();
    // The folder a code tool reads (its `worktree` argument, the worktree of
    // `path`, the one the agent works in, or the tab's), with the note its
    // answer starts with.
    Git::Picked pickCodeFolder(const QJsonObject &arguments, const QString &path);
    // blast_radius (src/agentblast.cpp, docs/blast-radius.md): the code map
    // at a turn's start, the check at its end, what the chat shows and the
    // agent hears, and the agent's tool.
    void setUpBlast();
    void blastTurnStarted();
    void blastTurnEnded(const QString &stopReason);
    void runBlastCheck();
    void blastReport(const Blast::Report &report, const QString &root);
    void deliverBlast();
    void blastTool(int callId, const QJsonObject &arguments);
    void answerWaitingBlastCalls();
    // run_tests and test_setup (src/agenttests.cpp, docs/run-tests.md).
    void setUpTests();
    void appendTestTools(QJsonArray &tools, const QJsonObject &worktreeArgument) const;
    void runTestsTool(int callId, const QJsonObject &arguments);
    void testSetupTool(int callId, const QJsonObject &arguments);
    void waitForTests(int callId);
    void showTests();
    struct Tests;
    void startTests(const QStringList &names, const QDateTime &changedSince, bool inCopy = false);
    void testsFinished(const TestRun::Result &result);
    void testsAsked(const std::shared_ptr<Tests> &tests, const TestRun::Result &result);
    void rememberReport(const std::shared_ptr<Tests> &tests, const QString &report);
    void showEndedTests(const std::shared_ptr<Tests> &tests, const TestRun::Result &result, const TestRun::Comparison &changes, const QString &report);
    void tellTests(const std::shared_ptr<Tests> &tests, const QString &report);
    void deliverTests();
    void dropTests();
    QString testsUnderWay() const;
    // "tests running", for the other agents; empty without a run.
    QString testsState() const;
    // Asks the user something of the app's own, as a permission card.
    // `then` hears whether they allowed it, and whether they answered at all.
    void askUser(const QString &title, const QString &command, std::function<void(bool allowed, bool answered)> then);
    void maybeCompact();
    bool compactOffered(bool *takesInstructions = nullptr) const;
    // Reads the cache's state from the transcript again, soon (once for a burst
    // of updates), and sets the timer for compacting before it goes cold.
    void promptCacheSoon();
    void readPromptCache();
    void coldCompact();
    bool wakeKeepsChat(); // not compacted before the cache goes cold, as the agent waits with wake_me
    qint64 appCompactPoint() const;
    qint64 agentCompactPoint() const;
    // How full the chat is and the plan's use, for the agent (agentusage.cpp):
    // the context_check and week_check tools, and the warning at 80 %.
    bool offersWeekCheck() const;
    QString contextWhere() const;
    // rtkToday: RTK's day in this project (`rtk gain --daily`), when it answered.
    QString contextCheckText(const QJsonObject &rtkToday = {}) const;
    QString weekCheckText() const;
    void checkUsageWarnings();
    QStringList usageWarnings() const;
    QString takeUsageWarning();
    void steerUsageWarning();
    void usageTool(int callId, const QString &tool);
    // A message from the app taken into the running turn: the adapter doesn't
    // echo it, so the chat and devices get it here.
    // Returns the chat row's message id.
    QString showSteeredMessage(const QString &sessionId, const QString &text);
    // The code map's answer to a repeated search (src/agentsearchanswer.cpp):
    // the agent's searches, reads and edits seen in its tool calls, the
    // answer sent into its turn, and what came of it, settled at the turn's
    // end and written to SearchAnswers' file.
    struct SearchCall {
        QString pattern;
        QStringList paths; // what it searched (none: the folder it ran in)
        QString output; // what it found, once the agent's adapter says
    };
    struct SearchPlace {
        QString rel; // from the root
        int line = 0;
        int lastLine = 0;
    };
    struct SearchAnswer {
        QString name;
        QString root;
        QString tab; // the tab's folder name, for the file
        QString sessionId;
        QString messageId; // the chat row
        QString text; // what the agent was told
        QList<SearchPlace> defs; // as sent: what later reads are compared with
        QStringList usedIn;
        QSet<QString> edited; // its files edited since, whose lines may have moved
        QDateTime sent;
        bool followed = false; // a read of a place it named
        bool searchedAgain = false;
        QString search; // the search's own hits: "agrees", "more" or not checked
        QString languageServer; // "agrees", "disagrees" or not checked
        QString lspPlace; // where the server pointed, when it disagreed
        bool lspPending = false;
        bool settled = false; // its turn has ended
        bool written = false;
    };
    void searchAnswerToolUpdate(const QString &toolCallId, const QJsonObject &update, const QString &status, const QStringList &edited);
    void searchSeen(const SearchCall &call);
    void sendSearchAnswer(const std::shared_ptr<SearchAnswer> &answer, const SearchCall &call);
    void checkSearchAnswerWithLsp(const std::shared_ptr<SearchAnswer> &answer, const QString &file, int line);
    void searchAnswerRead(const QString &path, int from, int to);
    void showSearchAnswerOutcome(const SearchAnswer &answer);
    static void writeSearchAnswer(SearchAnswer &answer);
    void settleSearchAnswers(bool chatEnds);
    // The reminder to look at several things at once (src/agentlooks.cpp):
    // the calls of the step under way, and what to do once it has ended.
    void lookToolUpdate(const QString &toolCallId, const QJsonObject &update);
    void lookStepEnded();
    void resetLooks();
    // extraAgentPaths as paths, for the chat's folder now.
    QStringList extraAgentRoots() const;
    // wake_me: what wakes the agent, in the chat that asked.
    struct Wake {
        QString sessionId;
        QString note;
        QString terminal; // "yours" or "own": when its running command finishes
        QString terminalTitle;
        QString file; // absolute: when it changes (or appears)
        double minutes = 0;
        QDateTime dueAt; // when `minutes` runs out
        QString reason; // why it woke, once it has; sent when no turn is running
        QString details; // e.g. the terminal's last lines
        bool notes = false; // when another agent sends a note (delivered as one)
        QString device; // "connects" or "leaves": when a device does
    };
    void wakeTool(int callId, const QJsonObject &arguments);
    void startWake(int callId, const Wake &wake);
    void fireWake(const QString &reason, const QString &details = {});
    void deliverWake();
    void deliverCompactThen();
    void clearWake(const QString &why);
    QString describeWake(const Wake &wake) const;
    // Notes (agentnotes.cpp).
    void appendNoteTools(QJsonArray &tools, QJsonObject &wakeProperties) const;
    void noteTool(int callId, const QString &tool, const QJsonObject &arguments);
    void deliverNotes();
    void deliverUrgent();
    bool canSteer() const
    {
        return m_supportsSteering;
    }
    QVariantList waitingMessages() const;
    // Whether a message from the user can go now, not when a turn ends.
    bool takesPromptNow() const;
    QString noteState() const;

    // The tool calls of this turn that haven't finished, oldest first.
    struct ActiveTool {
        QString id;
        QString kind;
        QString title;
        QString name; // the agent's tool name (toolCallName), if given
        QStringList paths; // its locations and its arguments' file paths
    };
    QList<ActiveTool> m_activeTools;
    QString m_lastChunk; // "thought" or "message": the agent's latest text this turn
    QString m_shownActivity;
    QString m_shownDetail;
    void trackTool(const QJsonObject &update, bool isNew);
    void updateActivity();
    QString noteDelivery() const;
    // get_selection's answer: the user's selections, newest first.
    QString selectionForAgent() const;
    // `path` relative to the project folder when it is inside it.
    QString projectRelativePath(const QString &path) const;
    void scheduleAppRestart(int callId, const QString &buildNote);
    void finishPendingRestart(const QString &stopReason);
    void cancelPendingRestart();
    QString readLogForAgent(const QJsonObject &arguments) const;
    QString describeError(int code, const QString &message, const QJsonValue &data) const;

    void appendLog(const QString &line);

    JsonRpcPeer *m_peer = nullptr;
    ChatModel *m_chat = nullptr;

    QString m_command = QStringLiteral("claude-agent-acp");
    QString m_agentId = QStringLiteral("claude-acp");
    QString m_tabId;
    bool m_onBreak = false;
    std::unique_ptr<DiagnosticLog> m_diagnostics; // while the user has it on
    TokenLog m_tokenLog; // what each turn used (TASKLIST item 65)
    WorkPlaces m_workPlaces; // where the agent edits and runs its commands, which the code tools follow
    QString m_diagnosticLogPath;
    bool m_agentHeardDiagnosticLog = false; // what the agent was last told: on or off
    QString m_environment;
    QString m_workingDirectory;
    QString m_resolvedProgram;
    QStringList m_resolvedArguments;

    Status m_status = Stopped;
    QString m_statusMessage;
    bool m_initialized = false;
    QJsonObject m_initializeResult;
    QJsonObject m_sessionSetup; // the session/new or session/load result
    QJsonArray m_configOptionsJson; // as the agent last sent them
    QJsonArray m_sessionLog;
    qint64 m_sessionLogDropped = 0;
    int m_sessionLogGeneration = 0;
    QString m_nextChatDevice; // setNextChatFromDevice, until session/new answers
    int m_nextChatJournalEntries = 0;
    struct LinkedImages {
        QStringList paths;
        QJsonArray items; // {"type": "content", "content": {image}}
    };
    QHash<QString, LinkedImages> m_deviceToolImages; // by toolCallId
    QSet<QString> m_sendFileTools; // toolCallIds of SendUserFile calls
    QString m_namedText; // the reply being streamed, for the images it names
    QJsonValue m_namedMessageId;
    QHash<QString, QJsonObject> m_permissionParams;
    bool m_shuttingDown = false;

    QString m_agentName;
    QString m_agentInfoName;
    QString m_agentInfoTitle;
    QString m_agentVersion;
    bool m_supportsImages = false;
    bool m_supportsEmbeddedContext = false;
    bool m_canCloseSession = false;
    bool m_canListSessions = false;
    bool m_canLoadSessions = false;
    bool m_canResumeSessions = false;
    // configOptions on session/new (the agent's sessionCapabilities.options).
    bool m_supportsInitialOptions = false;
    bool m_supportsSystemPrompt = false;
    bool m_supportsHttpMcp = false;
    bool m_tabletListed = false;
    QStringList m_appsListed;
    bool m_welcomeAgents = true;
    bool m_tellLastChat = true;
    bool m_dailyClothes = true;
    QString m_blastRadius = QStringLiteral("agent");
    bool m_searchAnswers = true;
    // This chat's searches for each code name, the names answered (or asked
    // about with code_map), the search calls still running, this turn's
    // answers still open, and this turn's counts for the file.
    QHash<QString, int> m_searchCounts;
    QSet<QString> m_searchAnswered;
    QHash<QString, std::shared_ptr<SearchCall>> m_searchCalls;
    QList<std::shared_ptr<SearchAnswer>> m_searchAnswersOpen;
    int m_searchAnswersThisTurn = 0;
    int m_turnSearches = 0;
    int m_turnCodeMapCalls = 0;
    // The step's calls, each with how many things it looks at (0: it does
    // more than look); the steps in a row that looked at one thing; and the
    // reminders sent this turn.
    bool m_remindLooks = true;
    QHash<QString, int> m_stepLooks;
    int m_looksInARow = 0;
    int m_lookReminders = 0;
    // blast_radius's maps: this turn's start, and the start of the chat's
    // first checked turn (for since "chat"). Read on a worker thread.
    std::shared_ptr<const CodeMap> m_blastBefore;
    std::shared_ptr<const CodeMap> m_blastChatStart;
    QString m_blastChatStartRoot;
    // The folder this turn's start map is of (the tab's, or the worktree the
    // agent works in), and the note its answers start with; the tab's
    // folder; and where WorkPlaces stood as the turn started.
    QString m_blastRoot;
    QString m_blastNote;
    QString m_blastTab;
    int m_blastMark = 0;
    // Counts turns, so a start's map that comes after its turn is dropped.
    int m_blastTurn = 0;
    bool m_blastTurnOpen = false;
    // This turn is checked when it ends (not a /compact or the tour), and it
    // ended before its start's map was read.
    bool m_blastChecks = false;
    bool m_blastEndedEarly = false;
    // The start's map is being read, and the tool's calls waiting for it.
    bool m_blastReading = false;
    QList<std::pair<int, QJsonObject>> m_blastWaitingCalls;
    // This tab's run of its tests, and a result waiting for the turn to end,
    // with the chat it's for.
    std::shared_ptr<Tests> m_tests;
    QString m_testsMessage;
    QString m_testsMessageFor;
    // The guard on what the agent hears: once per message from a person,
    // and each finding (Blast::Finding::key) once in a chat.
    bool m_blastToldSinceUser = false;
    QSet<QString> m_blastToldKeys;
    // For the agent, sent once it can take it.
    QString m_blastMessage;
    bool m_dressOffered = false; // get_dressed is in this chat's tools (decided as it starts)
    // The chat has had a turn (or was reopened with its history). Until then
    // the app adds nothing of its own: Claude's adapter names a chat after its
    // first message, which should be the user's.
    bool m_chatHasTurn = false;
    bool m_lastChatRecapDue = false; // a new chat's first message gets lastChatRecap()
    // The new day's line for this message from a person, or "" (PixelPeople::takeNewDayLine).
    QString newDayLine(const QJsonArray &blocks);
    // Sends the tour (welcomeText) once the chat is idle, if it's due.
    void maybeWelcome();
    QString welcomeText() const;
    McpServer *m_toolServer = nullptr;
    // The language servers of this chat's folder, once the agent asked one
    // something, and when its turn started (for their sweep at its end).
    // The language servers' managers, one per folder the code tools read: the
    // tab's, and each worktree of it the agent worked in.
    QHash<QString, std::shared_ptr<Lsp::Manager>> m_lsp;
    QDateTime m_turnStarted;
    QPointer<QQuickItem> m_screenshotItem;
    QPointer<QQuickItem> m_screenshotFrame;
    QPointer<NoteBoard> m_noteBoard;
    QPointer<PhoneHost> m_phoneHost;
    int m_noteTurnsInARow = 0; // turns started by notes since a person last wrote
    bool m_noteTurnNext = false; // the prompt being sent delivers notes
    bool m_turnByNote = false; // the latest turn was started by a note
    QColor m_screenshotBackground;
    QString m_screenshotAccess = QStringLiteral("desktop");
    bool m_screenshotFrugal = false;
    bool m_canRestartApp = false;
    AgentTestWindow *m_testWindow = nullptr; // made at the first ui_start
    QStringList m_toolKeys; // the tool servers' keys, hidden in read_log's answers
    QString m_pixelPersonOffer; // the pixel_person tool this chat offers: "look", "shirt" or none (PixelPeople::offer)
    QString m_agentTerminal = QStringLiteral("ask");
    QString m_lspThreads = QStringLiteral("half");
    QString m_lspServersOff;
    QString m_extraAgentPaths;
    bool m_terminalAvailable = false;
    // Terminal tool calls the pane hasn't answered yet, with their time limits.
    QHash<int, QTimer *> m_terminalCalls;
    // The user's selections (noteSelection), by where they are.
    struct Selection {
        QString text;
        QVariantMap details;
        qint64 at = 0; // ms since the epoch, so the newest comes first
    };
    QHash<QString, Selection> m_selections;
    // The Viewer's file and the line last clicked (`path`, `cursorLine`),
    // for get_selection when nothing is selected.
    QVariantMap m_viewerSpot;
    std::optional<Wake> m_wake;
    // wake_me calls waiting for the terminal pane to find the running command.
    QHash<int, Wake> m_wakeCalls;
    QTimer *m_wakeTimer = nullptr;
    QPointer<QFileSystemWatcher> m_wakeWatcher;
    bool m_restartPending = false; // restarts when the current turn ends
    bool m_quitting = false; // the app quits soon (prepareToQuit): no new turns
    bool m_supportsSteering = false; // _session/steering (sendUrgent)
    QString m_urgentText; // sendUrgent's message for the end of this turn
    bool m_turnByApp = false; // the latest turn was started by the app, not a person
    QPointer<QProcess> m_buildProcess;
    // SHA-1 of the image sent to the agent -> the full-size file, so the chat
    // shows (and opens) the full-size screenshot.
    QHash<QString, QString> m_screenshotFiles;
    // The last screenshot of each target, for `zoom`.
    struct LastCapture {
        QString path; // full size
        QSize fullSize;
        QSize shownSize; // as the agent saw it
        QDateTime takenAt;
    };
    QHash<QString, LastCapture> m_lastCaptures;
    QVariantList m_authMethods;

    QString m_sessionId;
    QString m_sessionTitle;
    QString m_savedTitle;
    QVariantList m_modes;
    QString m_currentModeId;
    QVariantList m_configOptions;
    QVariantList m_availableCommands;
    QVariantList m_planEntries;
    QString m_planMarkdown;
    QString m_planTitle;
    QStringList m_progressSteps; // the plan, when it comes from a progress tool
    int m_progressDone = 0;
    QList<ChangedFile> m_changedFiles;
    qint64 m_contextUsed = 0;
    qint64 m_contextSize = 0;
    QString m_costText;
    bool m_reportsPlanUsage = false; // its agent sent the plan's use (Claude)
    // The usage warnings (agentusage.cpp): warned since the last crossing, and
    // due to be told; per chat. The plan's windows by PlanUsage's keys.
    bool m_contextWarned = false;
    bool m_contextWarningDue = false;
    QSet<QString> m_planWarned;
    QSet<QString> m_planWarningsDue;
    bool m_usageSteering = false; // a warning on its way into the turn
    int m_compactAt = 250000;
    QString m_compactInstructions;
    QString m_claudeModel; // the model Claude's usage updates name
    qint64 m_agentCompactSeenAt = 0; // where the agent last compacted by itself
    bool m_compactArmed = true; // until it compacts, then again once below the point
    bool m_compactDue = false; // a turn ended: check after it
    bool m_compacting = false; // our /compact turn runs
    bool m_compactCommand = false; // any /compact turn (app's or user's) runs
    bool m_compactCardSeen = false; // the agent sent a compact tool call this turn
    QDateTime m_skillTextsDue; // when a compaction ended whose skill texts weren't looked at yet
    qint64 m_skillTextsOf = 0; // the chat's tokens after it
    qint64 m_compactBeforeTokens = 0; // context size before /compact started
    qint64 m_compactStartedAt = 0;
    // Set when /compact ends without a drop yet: some agents (Antigravity
    // 1.5.25, observed 2026-12-08) report the summarization call's usage
    // during /compact and only send the smaller context on the next turn's
    // first usage_update. Checked once on that next usage_update.
    struct PendingCompact {
        QString by;
        qint64 before = 0;
        qint64 durationMs = 0;
    };
    std::optional<PendingCompact> m_compactPending;
    bool m_instructionsBackDue = false; // resend instructions after compaction (!m_supportsSystemPrompt)
    std::optional<QString> m_compactRequested; // compact_after_turn's instructions
    // compact_after_turn's `then`: what the agent carries on with, sent to it
    // once that compaction is done (due), or with the user's message if that
    // comes first.
    QString m_compactThen;
    bool m_compactThenDue = false;
    struct ModelSwitch {
        QString key; // its card's
        QString model; // the model option's value
        QString modelName;
        QString effort; // the effort option's value, or ""
        QString effortName;
        QString instructions; // compact_after_turn's, for "now"
        bool approved = false; // "now" or "later"
        bool armed = false; // compacted since it was approved: switch when the turn ends
        QString state; // its card's (ChatModel::setSwitchState)
        QString outcome;
        QJsonObject card; // for devices: what doesn't change
    };
    std::optional<ModelSwitch> m_modelSwitch;
    bool m_modelSwitching = false; // its set_config_option requests are out
    std::function<void()> m_afterSwitch; // a prompt sent meanwhile
    int m_switchCards = 0;
    QString m_switchNews; // for the agent, with the next message: what it runs on now
    // The journal (TASKLIST item 59): an entry asked for by a warning and not
    // yet written; its one reminder sent; a turn ended as it should (check
    // after it); the chat compacted (hand its last entry back).
    bool m_journalDue = false;
    bool m_journalReminded = false;
    bool m_journalCheckDue = false;
    bool m_journalStartChecked = false; // this chat's first message looked for the project's journal
    bool m_journalBackDue = false;
    bool m_journalSteering = false; // the entry on its way into the turn

    QSet<QString> m_staleSessions; // sessions we left; their late updates are ignored
    QHash<QString, QJsonValue> m_pendingPermissions; // requestKey -> JSON-RPC id
    // Those the app asks itself (askUser): no JSON-RPC id, but who hears the answer.
    QHash<QString, std::function<void(bool allowed, bool answered)>> m_appQuestions;
    // The app's own "Always allow" options (chat / project), for agents without allow_always.
    struct ChatAllowOffer {
        QString sessionId;
        QString project;
        QString agent;
        QStringList rules; // what it covers (chatAllowRule): a tool, a command, or a command's starts
        QStringList labels; // each rule's, shown in "Always allowed here" and Settings
        QString allowOnce; // the agent's Allow, which answers it
        bool allowProject = false;
    };
    QHash<QString, ChatAllowOffer> m_chatAllowOffers; // requestKey -> offered with it
    int m_permissionCounter = 0;
    QHash<QString, QList<DiffInfo>> m_toolDiffs;
    QHash<QString, TerminalState> m_terminals;
    std::optional<QueuedPrompt> m_queuedPrompt;
    // The blocks of the prompt that runs, to tell its echo from a message
    // sent from elsewhere meanwhile (see isPromptEcho).
    QJsonArray m_promptBlocks;
    bool m_remoteControl = false;
    QString m_remoteControlUrl;
    int m_remoteControlCommand = 0; // the /remote-control prompt that runs: 1 on, -1 off
    QString m_remoteControlReply;
    // The id devices get on the command's answer (it comes without one).
    QString m_remoteControlMessageId;
    // A turn that came from elsewhere (see remoteTurnStarted). ACP v1 says
    // when one starts and ends with nothing but its updates: it ends at the
    // usage update with a cost that every result brings, or when it has been
    // quiet for a while (m_remoteTurnTimer).
    // This chat's messages typed elsewhere (ChatMemory::remoteMessages).
    QSet<QString> m_remoteMessages;
    // The open chat's messages sent into a turn (ChatMemory::steeredKey), to
    // mark them in a replay.
    QSet<QString> m_steeredMessages;
    QList<Waiting> m_waiting;
    QString m_replaySteeredId; // the replayed message marked as sent into a turn, for its pictures
    bool m_remoteTurn = false;
    bool m_remoteTurnCancelled = false;
    QTimer *m_remoteTurnTimer = nullptr;

    bool m_resumeLastChat = true;
    QString m_resumeChatId;
    bool m_resumeOnCreate = false; // the next createSession() may reopen the folder's last chat
    QString m_pendingLoadId; // the next createSession() loads this chat
    bool m_replaying = false;
    QVariantList m_sessions;
    bool m_sessionsLoading = false;
    int m_sessionListGeneration = 0;
    QHash<QString, qint64> m_toolStartedAt; // tool call id -> ms since epoch
    QSet<QString> m_toolRunning;

    QStringList m_recentStderr;
    QStringList m_log;
    QTimer m_logTimer;
    std::optional<PromptCache::State> m_promptCache;
    QTimer m_promptCacheRead; // promptCacheSoon()
    QTimer m_coldTimer; // compacting before the cache goes cold: checks the time until then
    int m_compactBeforeCold = 100000;
    bool m_coldCompactDue = false;
    QDateTime m_coldCompacted; // the last request a compaction was sent after: once each
};
