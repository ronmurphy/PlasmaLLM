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
  - `id: "model"` (`category: "model"`), with values:
    - `gemini-4-neon` ("Gemini 4 Neon")
    - `gemini-4-carbon` ("Gemini 4 Carbon")
    - `gemini-4-hydrogen` ("Gemini 4 Hydrogen")
    - `gemini-pro-orchestrator-neon` ("Orchestrator (Neon)")
    - `gemini-pro-orchestrator` ("Orchestrator (Carbon)")
    - `gemini-pro-orchestrator-argon` ("Orchestrator (Argon)")
    - `claude-opus-5-5` ("Claude Opus 5.5")
    - `claude-sonnet-5-5` ("Claude Sonnet 5.5")
  - `id: "thought_level"` (`category: "thought_level"`, values `low`, `medium`, `high`, `xhigh`)
  - `id: "mode"` (`category: "mode"`, values `default`, `accept-edits`, `auto`, `plan`)
- `models.availableModels` (in `session/new` / `session/load`) lists effort-suffixed IDs such as `gemini-4-neon-high` and `claude-opus-5-5-medium`, whereas `configOptions` splits base model and thinking level.
- `session/set_config_option` works and emits `current_mode_update`, `config_option_update`, and `available_commands_update`.

## Tool calls (`tool_call` and `tool_call_update`)

Tool updates carry a top-level `name` and no `_meta.claudeCode`:

- **Fields:** `toolCallId`, `name`, `args`, `rawInput` (same object as `args`), `status` (`in_progress`, `pending`, `completed`, `failed`), `kind` (`read`, `execute`, `other`, …), `title`, `locations` (`[{"path": "..."}]` on file tools), `rawOutput`, `content` (`[{"type": "content", "content": {"type": "text", "text": "..."}}]`).
- **MCP tool naming:** single underscores, `mcp_<server>_<tool>` (e.g. `mcp_plasmallm_read_log`, `mcp_tablet_tap`), with titles like `Run mcp_plasmallm_read_log`. Claude uses double underscores (`mcp__<server>__<tool>`).
- **Command tools:** `name: "run_command"`, `kind: "execute"`, with the shell command in `rawInput.CommandLine` (rather than `rawInput.command`), and `rawOutput` as an object `{"output": "...", "exit_code": 0}`.
- **File tools:** `name: "read_file"`, `kind: "read"`, path in both `locations[].path` and `rawInput.Path`.
- **Plan / progress:** Antigravity does not emit `sessionUpdate: "plan"`. Instead it calls `name: "update_steps"` with `rawInput.steps` as an array of `{"title": "...", "status": "pending" | "in_progress" | "done" | "skipped" | "failed"}`.
- **Permissions (`session/request_permission`):** Every MCP call escalates in Auto mode with `_meta.antigravity.autoReview` (`decision: "escalated"`, `trigger.type: "default_fallback"`) and only two options: `allow` (`allow_once`) and `deny` (`reject_once`). Plasma LLM answers for the user in three ways:
  - Its `read` and `seen` tools (`appToolOf()`) are approved in any mode.
  - For everything else without `allow_always` it adds its own "Always allow … ▾" (companion protocol 35): `plasmallm-allow-in-chat` and `plasmallm-allow-in-project` (every chat of this agent in this project folder), both `allow_always`, answered to the agent as `allow`. A command (`rawInput.CommandLine`) is allowed by how it starts (`git commit …`, each part of a chained command needing its own; `src/commandstart.*`), only as written when a start would promise too much (rm, sudo, git push, a command substitution, output to a file) or when only the title names it, and not at all when it is a script written into the command (`python3 -c '…'`, several lines). `restart_app` is never offered either. The rules are saved in `~/.local/share/plasmallm/allow-rules.json` (chat rules unused for 30 days are dropped) and listed with Remove in the chat's menu ("Always allowed here…") and Settings → Agents.
  - In the agent's `auto` mode (the `mode` config option, kept in step with `current_mode_update`), it also answers `allow` for `note_send`, the tablet's tools and connected apps' tools, matched against each server's real tool list (so another server called, say, `plasmallm_x` is not taken for ours). `terminal_send`, `terminal_preference`, `extra_paths`, `restart_app`, other servers' tools and shell commands (`run_command`) still ask.

## Usage, quotas and turn results

- **`usage_update`:** Contains only `{"sessionUpdate": "usage_update", "used": N, "size": 1048576}` — **no `_meta`, no `cost`, and no plan/quota/rate-limit/reset fields.** The header context bar and `context_check` work from `used` and `size`.
- **`session/prompt` result:** Contains only `stopReason` and a single aggregate `usage` object: `inputTokens`, `outputTokens`, `cachedReadTokens`, `cachedWriteTokens`, `thoughtTokens`, `totalTokens`. **No `_meta`, no `cost`, and no per-model breakdown.** `TokenLog` records `input`, `output`, `cacheRead`, `cacheWrite`, and `thought` (keeping `thoughtTokens` separate from `output`).
  - **Token math observed live (2026-12-08):** across turns, `inputTokens + outputTokens + cachedReadTokens == totalTokens` exactly (with `cachedWriteTokens == 0`), for example `434559 + 91276 + 34384296 = 34910131` (`thoughtTokens: 40650`) and `3142 + 4298 + 342982 = 350422` (`thoughtTokens: 44`). Thus `inputTokens` is **uncached** input only (it does not include `cachedReadTokens`), and `thoughtTokens` is not added on top of `outputTokens` in `totalTokens`. Summing `input + output + cacheRead + cacheWrite` matches `totalTokens` without double-counting cache or thinking tokens.
- **`initialize` `_meta.antigravity.tier` and ACP extension methods:**
  - `agentCapabilities._meta.antigravity.tier` is the boolean capability flag `true` (`_meta.antigravity: { tier: true, systemPrompt: { append: true }, autoReview: true }`). In the `agy` binary (`cli/acp/auth`), `TierInfo.Meta` / `(*Server).tierMeta` attaches account tier metadata (`tierId` / `tierDisplayName`) during authentication, not 5-hour/weekly quota percentages or reset times.
  - Inspecting all JSON-RPC handlers on `cli/acp/server.(*Server)` in `agy` 1.4.8 shows **no** custom `_antigravity/*` ACP extension method for quota or usage — only the standard ACP methods (`initialize`, `authenticate`, `logout`, `$/cancel_request`, `session/{new,load,list,prompt,cancel,close,fork,set_mode,set_model,set_config_option}`). Although the underlying language server inside `agy` has `RetrieveUserQuotaSummary`, `agy acp` does not expose it over ACP.
- **On-disk quota cache:** None found under `~/.gemini` (and `~/.antigravity` does not exist when only `agy` CLI is installed). `cli/store/quota_manager.go` caches quota in memory rather than writing a quota file to disk.
- **Commands & CLI (checked on `agy` CLI `1.4.8` / ACP `1.5.25`):**
  - `available_commands_update` has **no** `/usage`, `/quota`, `/status`, or `/cost` command.
  - `agy help` lists `agent`, `agents`, `changelog`, `help`, `install`, `mcp`, `mic-serve`, `models`, `plugin`, `plugins`, `remote-control`, `update`. `agy models --help` shows only `List available models` (`-h`/`--help`; changelog also notes `--output-format json|stream-json`), and `entrypoints.modelsReport` lists models/effort without quota percentages or reset times.
  - `agy usage` is **not** registered in CLI `1.4.8` (`agy usage` exits with `Error: unexpected argument "usage"`; the binary's internal changelog notes it was added in a later 1.5.22 track).
  - **Non-interactive quota route already in `agy` 1.4.8:** `agy changelog` and `cli/printmode/headless_commands.go` (`usageReport`, `quotaData`, `quotaJSON`, `groupJSON`, `creditsJSON`) document **`agy -p "/usage" --output-format json`** (and `-p "/quota"`, `-p "/credits"`). Print mode answers these read-only slash commands directly with structured quota groups (`remaining_percentage`, `reset_time`, `remaining_credits`) **without starting an agent turn, spending quota, or leaving a conversation behind**. (Not yet run live outside the sandbox; needs one unsandboxed test run to confirm the exact JSON payload.)
- **Cost estimation:** Antigravity is a subscription with 5-hour and weekly quota pools (separate pools for Gemini vs. Claude/GPT models), so a dollar figure would mislead; prefer real quota percentages (if fetched cleanly) or Plasma LLM token totals as fallback.

## `agy` permission settings (for shell commands)

Plasma LLM's Auto-mode auto-approval is intentionally limited to Plasma LLM's own MCP servers so it never overrules `agy`'s reviewer on shell commands. Users who want fewer shell-command prompts can configure `agy`'s own settings instead:

- **Config file:** `~/.gemini/antigravity-cli/settings.json` (not created by default; `agy acp` loads it via `acp/server/server.loadSettings` and `settingsProvider`).
- **Command allow/ask/deny rules (`permissions`):** Precedence is `deny > ask > allow`. Commands use `command(<prefix>)` (word-by-word prefix match), `command(*)` (wildcard), or `command(regex:<pattern>)`:
  ```json
  {
    "permissions": {
      "allow": ["command(git status)", "command(cmake --build)"],
      "ask": [],
      "deny": []
    }
  }
  ```
- **Tool permission mode (`toolPermission`):** `"request-review"` (default: workspace sandbox auto-runs, unsandboxed commands/edits prompt), `"always-proceed"` (Turbo equivalent — auto-approves tool confirmations while still honoring `deny` rules), or `"strict"`. `--dangerously-skip-permissions` skips tool prompts for one CLI run (plans still wait for review).
- Interactive `/permissions` and `/config` in `agy` edit these settings; in ACP sessions, editing `~/.gemini/antigravity-cli/settings.json` directly is the equivalent (not yet live-tested under `agy acp`).

## `agy remote-control` (research notes)

Checked via `agy remote-control --help` / `start --help` / `status --help`, `agy changelog`, and the `agy` binary (without starting the daemon):

1. **What it offers:** `agy remote-control start` registers an always-on headless background daemon (`systemd` user service on Linux, or background fallback; `--name` labels the machine, `--session` limits it to the login session) that connects outbound via an authenticated WebRTC/WebChannel mesh (`MeshDaemon`) to Antigravity's website (`antigravity.google`) so local sessions and `settings.json` can be viewed and controlled from a browser. (`--remote-control` / `/remote-control` does the same for a single interactive session.)
2. **Quota figures:** Yes — the relay proxies `LanguageServerService` RPCs including `RetrieveUserQuotaSummary`, `GetUserStatus`, and `ClaimBankedQuotaReset`, which is how the browser UI shows quota pools and refresh timers. That transport is tied to Google's web relay, not a local API for Plasma LLM.
3. **Conflicts with Plasma LLM:** Yes. `remote-control` runs a shared local CLI server and shares conversation storage/settings; opening the same conversation in both a browser Remote Control session and a Plasma LLM `agy acp` tab can interleave turns/writes (`agy` itself warns when a conversation is already open in another CLI instance), and browser edits write back to `settings.json`. Not recommended alongside Plasma LLM.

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
