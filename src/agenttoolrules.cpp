// Safeguards for the app's own tools (TASKLIST item 43, as in Kognit): every tool sits in one group, and what the agent reads about the
// tools names only tools it can call. toolProblems() says what's wrong, for
// the tests to check in each setup the tool list depends on.

#include "agentsession.h"
#include "mcpserver.h"
#include "phonehost.h"
#include "toolnames.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

using namespace Qt::StringLiterals;

namespace
{
// Every tool of the "plasmallm" server, in one group:
// - "read": changes no file, setting or data (its readOnlyHint is true);
//   `show` only changes what the side panel shows;
// - "seen": changes something the user sees in the app as it happens and can
//   undo or cancel there (a wake, the to-do list, the agent's own look, its
//   own offscreen test window, a run of the tests), or that the app itself
//   asks the user about (test_setup, whose command must be approved even by
//   an agent that is always allowed);
// - "asks": anything else, which the user should approve.
// A new tool goes in here, or the tests fail.
const QHash<QString, QString> &toolGroups()
{
    static const QHash<QString, QString> groups{
        {u"app_status"_s, u"read"_s},
        {u"blast_radius"_s, u"read"_s},
        {u"chat_search"_s, u"read"_s},
        {u"journal_read"_s, u"read"_s},
        {u"code_map"_s, u"read"_s},
        {u"context_check"_s, u"read"_s},
        {u"devices"_s, u"read"_s},
        {u"find_implementations"_s, u"read"_s},
        {u"find_references"_s, u"read"_s},
        {u"get_selection"_s, u"read"_s},
        {u"go_to_definition"_s, u"read"_s},
        {u"notes_read"_s, u"read"_s},
        {u"read_log"_s, u"read"_s},
        {u"screenshot"_s, u"read"_s},
        {u"show"_s, u"read"_s},
        {u"terminal_read"_s, u"read"_s},
        {u"ui_get_item"_s, u"read"_s},
        {u"ui_screen"_s, u"read"_s},
        {u"ui_wait_for"_s, u"read"_s},
        {u"week_check"_s, u"read"_s},
        {u"compact_after_turn"_s, u"seen"_s},
        {u"get_dressed"_s, u"seen"_s},
        {u"pixel_person"_s, u"seen"_s},
        {u"todo_add"_s, u"seen"_s},
        {u"todo_done"_s, u"seen"_s},
        {u"journal_write"_s, u"seen"_s},
        {u"wake_me"_s, u"seen"_s},
        {u"run_tests"_s, u"seen"_s},
        {u"test_setup"_s, u"seen"_s},
        {u"ui_key"_s, u"seen"_s},
        {u"ui_scroll"_s, u"seen"_s},
        {u"ui_start"_s, u"seen"_s},
        {u"ui_stop"_s, u"seen"_s},
        {u"ui_tap"_s, u"seen"_s},
        {u"ui_type"_s, u"seen"_s},
        {u"extra_paths"_s, u"asks"_s},
        {u"note_send"_s, u"asks"_s},
        {u"restart_app"_s, u"asks"_s},
        {u"terminal_preference"_s, u"asks"_s},
        {u"terminal_send"_s, u"asks"_s},
    };
    return groups;
}

// Every "description" in a tool's definition, its arguments' included.
void collectDescriptions(const QJsonValue &value, QStringList &out)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (it.key() == u"description"_s && it.value().isString()) {
                out.append(it.value().toString());
            } else {
                collectDescriptions(it.value(), out);
            }
        }
    } else if (value.isArray()) {
        for (const QJsonValue &item : value.toArray()) {
            collectDescriptions(item, out);
        }
    }
}

bool namesWord(const QString &text, const QString &word)
{
    const QRegularExpression pattern(u"(?<![A-Za-z0-9_])"_s + QRegularExpression::escape(word) + u"(?![A-Za-z0-9_])"_s);
    return pattern.match(text).hasMatch();
}
}

QString AgentSession::toolGroup(const QString &tool)
{
    return toolGroups().value(tool);
}

QString AgentSession::appToolOf(const QJsonObject &toolCall)
{
    // Only the first name given counts, and only as a whole name, so a command
    // whose title mentions a tool isn't taken for it.
    const QJsonObject claude = toolCall.value(u"_meta").toObject().value(u"claudeCode").toObject();
    const QString serverMeta = claude.value(u"mcpServer").toObject().value(u"name").toString();
    if (!serverMeta.isEmpty() && serverMeta != u"plasmallm"_s) {
        return {};
    }
    const auto [server, tool] = ToolNames::splitMcpToolName(ToolNames::toolCallName(toolCall, true));
    static const QRegularExpression validTool(u"^[A-Za-z0-9_]+$"_s);
    return server == u"plasmallm"_s && validTool.match(tool).hasMatch() ? tool : QString();
}

namespace
{
bool serverHasTool(const McpServer *server, const QString &tool)
{
    if (!server || tool.isEmpty()) {
        return false;
    }
    for (const QJsonValue &v : server->tools()) {
        if (v.toObject().value(u"name").toString() == tool) {
            return true;
        }
    }
    return false;
}
} // namespace

std::pair<QString, QString> AgentSession::ownMcpToolOf(const QJsonObject &toolCall) const
{
    const QJsonObject claude = toolCall.value(u"_meta").toObject().value(u"claudeCode").toObject();
    const QString serverMeta = claude.value(u"mcpServer").toObject().value(u"name").toString();
    struct KnownServer {
        QString name;
        const McpServer *server = nullptr;
    };
    QList<KnownServer> servers;
    auto addServer = [&servers](const QString &name, const McpServer *server) {
        if (name.isEmpty()) {
            return;
        }
        for (const KnownServer &existing : servers) {
            if (existing.name == name) {
                return;
            }
        }
        servers.append({name, server});
    };
    if (m_toolServer && !m_toolServer->url().isEmpty()) {
        addServer(u"plasmallm"_s, m_toolServer);
    }
    if (m_tabletListed && m_phoneHost) {
        addServer(u"tablet"_s, m_phoneHost->tabletServer());
    }
    if (m_phoneHost && !m_appsListed.isEmpty()) {
        for (const auto &[kind, server] : m_phoneHost->appServers()) {
            if (m_appsListed.contains(kind)) {
                addServer(kind, server);
            }
        }
    }
    // Longest server name first so a single-underscore app kind with "_"
    // (protocol 34) isn't split at an earlier underscore.
    std::sort(servers.begin(), servers.end(), [](const KnownServer &a, const KnownServer &b) {
        return a.name.size() > b.name.size();
    });
    QString name = ToolNames::toolCallName(toolCall, true).trimmed();
    // Title-only Antigravity requests carry "Run mcp_<server>_<tool>".
    if (name.startsWith(u"Run "_s)) {
        name = name.mid(4);
    }
    for (const QChar c : name) {
        if (c.isSpace()) {
            return {};
        }
    }
    static const QRegularExpression validTool(u"^[A-Za-z0-9_]+$"_s);
    for (const KnownServer &entry : servers) {
        if (!serverMeta.isEmpty() && serverMeta != entry.name) {
            continue;
        }
        for (const QString &prefix : {QString(u"mcp__"_s + entry.name + u"__"_s), QString(u"mcp_"_s + entry.name + u"_"_s)}) {
            if (name.startsWith(prefix)) {
                const QString tool = name.mid(prefix.size());
                if (!validTool.match(tool).hasMatch()) {
                    continue;
                }
                // Check against the server's real tool list so another server
                // named e.g. "plasmallm_evil" or "tablet_x" can't spoof ours.
                const bool known = entry.name == u"plasmallm"_s
                    ? (!toolGroup(tool).isEmpty() || serverHasTool(entry.server, tool))
                    : serverHasTool(entry.server, tool);
                if (known) {
                    return {entry.name, tool};
                }
            }
        }
    }
    return {};
}

bool AgentSession::autoAllowedInAutoMode(const QJsonObject &toolCall, QString *serverOut) const
{
    if (effectiveModeId() != u"auto"_s) {
        return false;
    }
    const auto [server, tool] = ownMcpToolOf(toolCall);
    if (server.isEmpty()) {
        return false;
    }
    if (server == u"plasmallm"_s) {
        // Keep asking for every "asks" tool except note_send (terminal_send,
        // terminal_preference, extra_paths and restart_app still ask).
        const QString group = toolGroup(tool);
        if (group != u"read"_s && group != u"seen"_s && tool != u"note_send"_s) {
            return false;
        }
    }
    if (serverOut) {
        *serverOut = server;
    }
    return true;
}

QString AgentSession::toolInstructions(const QJsonArray &tools, bool brief)
{
    QSet<QString> offered;
    for (const QJsonValue &tool : tools) {
        offered.insert(tool.toObject().value(u"name").toString());
    }
    // Each sentence only when all the tools it names are offered.
    // `text` is the guide as the MCP server's instructions (what Claude reads);
    // `brief` is the shorter wording for the in-chat block, which an agent
    // without a systemPrompt gets in its first message and again after each
    // compaction, so every token there is paid more than once.
    struct Part {
        QStringList tools;
        QString text;
        QString brief;
    };
    static const QList<Part> parts{
        {{u"screenshot"_s},
         u"screenshot lets you see what the user sees (the app's window, or the whole desktop when allowed), e.g. to check a UI you changed."_s,
         u"screenshot captures the app window or desktop (when allowed)."_s},
        {{u"read_log"_s},
         u"read_log shows the app's log: the ACP messages between the app and you, and your adapter's stderr, for debugging."_s,
         u"read_log shows recent ACP traffic and adapter stderr."_s},
        {{u"todo_add"_s, u"todo_done"_s},
         u"todo_add and todo_done keep the project's to-do list (TASKLIST.md), shared with the user."_s,
         u"todo_add and todo_done update the shared TASKLIST.md."_s},
        {{u"show"_s},
         u"show opens a file at a line (or a tab) in the app's side panel for the user to see."_s,
         u"show opens a file or tab in the side panel."_s},
        {{u"get_selection"_s},
         u"get_selection reads what the user selected in the side panel."_s,
         u"get_selection reads the user's side-panel selection."_s},
        {{u"wake_me"_s},
         u"wake_me sends you a message later (a command finished, a file changed, some minutes passed), so you can end your turn instead of waiting."_s,
         u"wake_me wakes you later (command done, file changed, or timer) so you can end your turn."_s},
        {{u"note_send"_s, u"notes_read"_s},
         u"In the app's window, where each tab is a project with its own agent, note_send and notes_read pass notes between those agents."_s,
         u"note_send and notes_read pass notes between project tabs' agents."_s},
        {{u"devices"_s},
         u"devices lists the phones and tablets using the chat (DroidACP)."_s,
         u"devices lists connected phones/tablets (DroidACP)."_s},
        {{u"app_status"_s},
         u"app_status says what the running app is and what a restart would change."_s,
         u"app_status reports the running build and pending changes."_s},
        {{u"code_map"_s},
         u"code_map says where a function or type is defined and who uses it, what a file defines and leans on, and what looks unused, by "
         "matching names across the project's code. When one search answers the question, search. When it would take two or more, ask "
         "code_map first, in one call: what a big file defines before reading part of it, who uses a name a search would also find in "
         "comments, notes and longer names, what extends a type, or what looks unused. Its answers give the lines to read. Check its "
         "suspects before removing anything."_s,
         u"code_map outlines files, definitions, callers, subclasses, and unused suspects by name; use it before multi-step searches "
         "(verify suspects before deleting)."_s},
        {{u"go_to_definition"_s, u"find_references"_s},
         u"go_to_definition and find_references ask a language server where something is defined and what uses it, exactly, for the "
         "languages their descriptions name: use them before changing or removing something others may use."_s,
         u"go_to_definition and find_references query language servers for exact definitions and uses before edits."_s},
        {{u"find_implementations"_s},
         u"find_implementations asks a language server what implements or overrides something: a class's subclasses, a virtual "
         "method's overrides, a trait's impls. Use it before changing what others must follow."_s,
         u"find_implementations queries language servers for subclasses, overrides, and trait impls."_s},
        {{u"context_check"_s},
         u"context_check says how full this chat is and how far from where it gets compacted; the app also tells you at 80%."_s,
         u"context_check reports context usage and compaction distance (warned at 80%)."_s},
        {{u"week_check"_s},
         u"week_check says how much of the Claude plan's 5-hour session and week is used (the whole account's), and when each "
         "resets; the app also tells you at 80%."_s,
         u"week_check reports Claude 5-hour/weekly plan usage and resets (warned at 80%)."_s},
        {{u"blast_radius"_s},
         u"blast_radius lists what code changes may have broken (a removed name still used, a call that no longer fits, a deleted "
         "file still imported, a doc still naming it), since your turn started, the chat's or a git commit: ask it (since a commit) before building, to see "
         "what a change may have broken. The app also checks when your turn ends."_s,
         u"blast_radius lists code/doc breakages since a turn, chat, or commit; check before building."_s},
        {{u"run_tests"_s, u"test_setup"_s},
         u"run_tests runs the project's tests with a command the user approved once (propose it with test_setup): the failures first with "
         "file and line, which are new since the last run, what was fixed or skipped. Use it instead of the test command in your shell; "
         "a long run goes on in the background and its result is sent to you."_s,
         u"run_tests runs the project's tests (command approved once with test_setup) and says what newly fails; use it instead of the shell."_s},
    };
    QStringList out{u"Tools of Plasma LLM, the desktop app the user is chatting with you in."_s};
    for (const Part &part : parts) {
        if (std::all_of(part.tools.cbegin(), part.tools.cend(), [&offered](const QString &name) {
                return offered.contains(name);
            })) {
            out.append(brief ? part.brief : part.text);
        }
    }
    return out.join(u' ');
}

QStringList AgentSession::toolProblems() const
{
    QStringList problems;
    if (!m_toolServer) {
        return {u"no tool server"_s};
    }
    QSet<QString> offered;
    for (const QJsonValue &v : m_toolServer->tools()) {
        offered.insert(v.toObject().value(u"name").toString());
    }
    if (m_tabletListed && m_phoneHost) {
        for (const QJsonValue &v : m_phoneHost->tabletServer()->tools()) {
            offered.insert(v.toObject().value(u"name").toString());
        }
    }
    const QStringList known = toolGroups().keys();

    // Every tool in one group, its readOnlyHint saying the same.
    for (const QJsonValue &v : m_toolServer->tools()) {
        const QJsonObject tool = v.toObject();
        const QString name = tool.value(u"name").toString();
        const QString group = toolGroup(name);
        if (group.isEmpty()) {
            problems.append(u"%1 is in no group (toolGroups in agenttoolrules.cpp)"_s.arg(name));
            continue;
        }
        const QJsonValue readOnly = tool.value(u"annotations").toObject().value(u"readOnlyHint");
        if (!readOnly.isBool()) {
            problems.append(u"%1 says nothing of readOnlyHint"_s.arg(name));
        } else if (readOnly.toBool() != (group == u"read"_s)) {
            problems.append(u"%1 is in \"%2\" but its readOnlyHint is %3"_s.arg(name, group, readOnly.toBool() ? u"true"_s : u"false"_s));
        }
    }

    // What the agent reads names only tools it can call: the server's
    // instructions any tool, the tools' descriptions those with a "_" (so
    // "show" and "devices" stay plain words there).
    const QString instructions = m_toolServer->instructions();
    for (const QString &name : known) {
        if (!offered.contains(name) && namesWord(instructions, name)) {
            problems.append(u"the server's instructions name %1, which isn't offered"_s.arg(name));
        }
    }
    for (const QJsonValue &v : m_toolServer->tools()) {
        const QJsonObject tool = v.toObject();
        QStringList texts;
        collectDescriptions(tool, texts);
        const QString text = texts.join(u'\n');
        for (const QString &name : known) {
            if (name.contains(u'_') && !offered.contains(name) && namesWord(text, name)) {
                problems.append(u"%1's description names %2, which isn't offered"_s.arg(tool.value(u"name").toString(), name));
            }
        }
    }
    // The app's guide for the chat and its welcome tour: names with a "_", and
    // a bullet starting with a tool's name ("  - show opens a file…").
    const QList<std::pair<QString, QString>> texts{{u"the chat's instructions"_s, systemPromptText()}, {u"the welcome"_s, welcomeText()}};
    for (const auto &[what, text] : texts) {
        for (const QString &name : known) {
            if (offered.contains(name)) {
                continue;
            }
            const QRegularExpression bullet(u"^\\s*- "_s + QRegularExpression::escape(name) + u"(?![A-Za-z0-9_])"_s,
                                            QRegularExpression::MultilineOption);
            if ((name.contains(u'_') && namesWord(text, name)) || bullet.match(text).hasMatch()) {
                problems.append(u"%1 names %2, which isn't offered"_s.arg(what, name));
            }
        }
    }
    problems.sort();
    return problems;
}
