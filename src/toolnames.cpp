#include "toolnames.h"

using namespace Qt::StringLiterals;

namespace ToolNames
{
QString toolCallName(const QJsonObject &toolCall, bool fallbackToTitle)
{
    // Claude's adapter puts the tool name in _meta.claudeCode.toolName;
    // Antigravity (`agy acp`, tried 2026-12-08) and other ACP agents put it in
    // top-level "name".
    QString name = toolCall.value(u"_meta").toObject().value(u"claudeCode").toObject().value(u"toolName").toString();
    if (name.isEmpty()) {
        name = toolCall.value(u"name").toString();
    }
    if (name.isEmpty() && fallbackToTitle) {
        name = toolCall.value(u"title").toString().trimmed();
    }
    return name;
}

std::pair<QString, QString> splitMcpToolName(const QString &name)
{
    QString text = name.trimmed();
    // Antigravity titles MCP tool calls "Run mcp_<server>_<tool>" (tried 2026-12-08).
    if (text.startsWith(u"Run "_s)) {
        text = text.mid(4);
    }
    // Only a whole tool name, so a shell command mentioning one isn't matched.
    for (const QChar c : text) {
        if (c.isSpace()) {
            return {};
        }
    }
    if (text.startsWith(u"mcp__"_s)) {
        const QString rest = text.mid(5);
        const qsizetype sep = rest.indexOf(u"__"_s);
        if (sep > 0 && sep + 2 < rest.size()) {
            return {rest.left(sep), rest.mid(sep + 2)};
        }
        return {};
    }
    if (text.startsWith(u"mcp_"_s)) {
        // Single-underscore form (Antigravity, tried 2026-12-08): splits at the
        // first underscore after "mcp_", so a server name containing an
        // underscore (such as a protocol-34 companion app kind) would split
        // inside the server name. Today only labels use non-built-in server
        // names; plasmallm and tablet contain no underscores.
        const QString rest = text.mid(4);
        const qsizetype sep = rest.indexOf(u'_');
        if (sep > 0 && sep + 1 < rest.size()) {
            return {rest.left(sep), rest.mid(sep + 1)};
        }
    }
    return {};
}

QString toolCommandInput(const QJsonObject &input)
{
    // Claude and Codex pass "command"; Antigravity's run_command passes
    // "CommandLine" (tried 2026-12-08).
    QString command = input.value(u"command").toString();
    if (command.isEmpty()) {
        command = input.value(u"CommandLine").toString();
    }
    return command;
}
} // namespace ToolNames
