# Antigravity (`agy acp`) protocol notes

Observed from a live `agy acp` session (`Antigravity ACP Server` 1.5.25, `protocolVersion: 1`, 2026-12-08) to guide Plasma LLM's ACP support without guessing.

## `initialize`

`agentCapabilities` reports:

- `loadSession: true` (also `load_session: true`)
- `promptCapabilities`: `image: true`, `audio: false`, `embeddedContext: true`
- `sessionCapabilities` (also `session_capabilities`): `resume: {}`, `close: {}`, `load: {}`, `list: {}`, `additionalDirectories: {}`, `fork: {}`
- `auth`: `logout: {}`
- `_meta.antigravity`: `tier: true`, `systemPrompt: { append: true }`, `autoReview: true`
- No `mcpCapabilities.http` — Plasma LLM connects its MCP servers over stdio through `plasmallm-mcp-bridge`.
- No standard `sessionCapabilities.systemPrompt` object (it advertises `_meta.antigravity.systemPrompt.append` instead), and no `_meta.steering.supported`.
- `authMethods` offers Google personal/business OAuth, API key, enterprise ADC, and a `terminal` method (`args: ["--login"]`).

## `session/new` and session options

- `session/new` returns `sessionId`, `models.availableModels`, `modes`, and `configOptions`.
- `configOptions` exposes three `select` controls:
  - `id: "model"` (`category: "model"`)
  - `id: "thought_level"` (`category: "thought_level"`, values `low`, `medium`, `high`, `xhigh`)
  - `id: "mode"` (`category: "mode"`, values `default`, `accept-edits`, `auto`, `plan`)
- `session/set_config_option` works and emits `current_mode_update`, `config_option_update`, and `available_commands_update`.

## Tool calls (`tool_call` and `tool_call_update`)

Tool updates carry a top-level `name` and no `_meta.claudeCode`:

- **Fields:** `toolCallId`, `name`, `args`, `rawInput` (same object as `args`), `status` (`in_progress`, `pending`, `completed`, `failed`), `kind` (`read`, `execute`, `other`, …), `title`, `locations` (`[{"path": "..."}]` on file tools), `rawOutput`, `content` (`[{"type": "content", "content": {"type": "text", "text": "..."}}]`).
- **MCP tool naming:** single underscores, `mcp_<server>_<tool>` (e.g. `mcp_plasmallm_read_log`, `mcp_tablet_tap`), with titles like `Run mcp_plasmallm_read_log`. Claude uses double underscores (`mcp__<server>__<tool>`).
- **Command tools:** `name: "run_command"`, `kind: "execute"`, with the shell command in `rawInput.CommandLine` (rather than `rawInput.command`), and `rawOutput` as an object `{"output": "...", "exit_code": 0}`.
- **File tools:** `name: "read_file"`, `kind: "read"`, path in both `locations[].path` and `rawInput.Path`.
- **Plan / progress:** Antigravity does not emit `sessionUpdate: "plan"`. Instead it calls `name: "update_steps"` with `rawInput.steps` as an array of `{"title": "...", "status": "pending" | "in_progress" | "done" | "skipped" | "failed"}`.
- **Permissions (`session/request_permission`):** Every MCP call escalates in Auto mode with `_meta.antigravity.autoReview` (`decision: "escalated"`, `trigger.type: "default_fallback"`) and only two options: `allow` (`allow_once`) and `deny` (`reject_once`). Plasma LLM's `appToolOf()` already auto-approves its `read` and `seen` tools, and adds "Always allow … in this chat" for tools without `allow_always`.

## Usage and turn results

- Emits `sessionUpdate: "usage_update"` with `used` and `size` (e.g. `1048576`), so the header context bar and `context_check` work already.
- Does not report `cost` in `usage_update`, and does not report plan/rate-limit percentages (`_claude/rateLimit`).
- The `session/prompt` result includes a standard ACP `usage` object: `inputTokens`, `outputTokens`, `cachedReadTokens`, `cachedWriteTokens`, `thoughtTokens`, `totalTokens`. `TokenLog` already records the first four.

## Commands and compaction

- `available_commands_update` lists built-in commands (`goal`, `compact`, `schedule`, `browser`, `plan`, `grill-me`, `teamwork`, `learn`, `boost`) plus installed skills.
- `compact` is listed with `name` and `description` and no `input` hint, so `compactOffered()` returns `true` with `takesInstructions = false` and Plasma LLM sends plain `/compact`.
- **Live `/compact` observed (2026-12-08):**
  - Sending `/compact` ran for ~33 s and returned `stopReason: "end_turn"` with no `compact` tool call and no reply text.
  - During the `/compact` turn itself, `agy acp` sent a `usage_update` with the **summarization call's** token count (slightly higher than before, e.g. `366k → 371k`), and the `session/prompt` result carried that same `usage`.
  - The actual post-compaction context size arrived on the **first `usage_update` of the next turn** (e.g. `371k → 38k`), before that turn's first tool call.
  - The compaction summary truncated the first-message `<system-reminder>` block containing Plasma LLM's instructions, confirming that re-sending instructions after compaction is needed while instructions go with the first message.

## Past chats (`session/list`)

- Supports `session/list`, `session/load`, `session/resume`, `session/close`, and `session/fork`.
- **Quirk observed:** `session/list` returns sessions from **all** working directories even when `params.cwd` is passed. Each returned session object includes its own `cwd` field, so the client should filter entries whose `cwd` does not match the tab's folder.

## Follow-ups this points to

1. **Unified tool-name helper** (`src/toolnames.*`: `_meta.claudeCode.toolName`, else `name`, else title) used across `agenttoolrules.cpp`, `agentsession.cpp`, `agentactivity.cpp`, `agentusage.cpp`, `tokenlog.cpp`, `diagnosticlog.cpp`, `SendUserFile`, and progress tools — plus reading `rawInput.CommandLine` alongside `rawInput.command`, and mapping `update_steps` into the Plan tab.
2. **Filter `session/list` by `cwd`** when entries carry a `cwd` field, so History only shows the current folder's chats for agents that ignore `params.cwd`.
3. **Non-Claude `/compact` accounting and instructions resend:** detect compaction on a context drop during `/compact` or on the next `usage_update` (as `agy acp` sends), ignore `/compact` turns with no drop, and re-send Plasma LLM's instructions once after compaction when `!m_supportsSystemPrompt`. Worth checking later: whether `_meta.antigravity.systemPrompt.append` lets Plasma LLM pass persistent system instructions at session creation so the first-message block and post-compaction resend aren't needed.
4. **Persistent approvals** across app restarts — needs design and UI sign-off with the user first.
