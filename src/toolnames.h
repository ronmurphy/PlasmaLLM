// Shared helpers for reading ACP tool call names, MCP server/tool splits,
// and shell command inputs across different agents. Qt Core only.

#pragma once

#include <QJsonObject>
#include <QString>

#include <utility>

namespace ToolNames
{
// The agent's name for a tool call: Claude's _meta.claudeCode.toolName,
// else top-level "name" (Antigravity and other ACP agents), else the title
// when fallbackToTitle is true.
QString toolCallName(const QJsonObject &toolCall, bool fallbackToTitle = false);

// Splits an MCP tool name ("mcp__<server>__<tool>" or "mcp_<server>_<tool>",
// with an optional leading "Run ") into {server, tool}, or {} if not one.
std::pair<QString, QString> splitMcpToolName(const QString &name);

// The shell command in a tool call's rawInput ("command" for Claude/Codex,
// "CommandLine" for Antigravity).
QString toolCommandInput(const QJsonObject &input);
} // namespace ToolNames
