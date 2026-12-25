# Companion protocol

How a companion app (DroidACP) talks to PlasmaLLM's phone access
(`src/phonehost.*`). This file is the single description of it: DroidACP's
docs link here. The plan and its reasons are in
[phone-companion-plan.md](phone-companion-plan.md).

**Current version: 36** (2026-12-22): a device Tailscale couldn't answer
for in time gets HTTP 503, "try again", instead of 403 (below, under
Connection). Version 35 (2026-12-08): persistent "Always allow" for agents
without their own `allow_always` (`plasmallm-allow-in-project` alongside
`plasmallm-allow-in-chat`, saved across restarts; `restart_app` is never
offered either). Version 34 (2026-12-06): an app on a device offers the agent
its own tools (an `acp` server with a `kind`), below, in "Version 34: apps'
own tools". Version 33 (2026-12-05): files of a chat's folder sent to a
device (`_plasmallm/get_file`) and a folder's list (`_plasmallm/list_files`),
below, in "Files and the journal". Version 32 (2026-12-05): a device's "start fresh" in its own
tab, even while that tab is in front on the laptop (`sameTab`), and how many
journal entries the new chat gets back (`journalEntries`), below. Version 31
(2026-12-05): files from a device into a chat's
folder (`_plasmallm/put_file`), a folder's journal (`_plasmallm/journal`)
and a new chat's folder made (`createFolder`), below. Version 30
(2026-12-04): the agent's suggested switch of model
(`_plasmallm/model_switch`, below). Versions 26–29 (2026-12-03):
each tab's prompt cache (`cache`, and after a compaction), the Claude
plan's use (`plan` in `_plasmallm/state`), and `/all` and `/msg` from a
device; "Versions" has each. Version 25 (2026-12-02): each device follows its own tab, so
the laptop and a phone can show two chats at once. Opening a chat from a
device no longer moves the laptop: the chat opens in the device's own tab
when nobody else uses it, otherwise in a new tab in the back. The tablet
hears of a person's messages in chats it doesn't show
(`_plasmallm/person_message`), for its hold (below, "Each device follows its
own tab"). Version 24: blast_radius's card (below). Version 23
(2026-11-28): a message while the agent works. A
device sends it with `_session/steering`, ACP's own method for it, and it
goes into the running turn, or waits for the turn to end when the agent
can't take it then; every screen shows it in purple, headed "You – while
it worked" (below, "A message while the agent works"). Version 22: a
device can ask for only a chat's last messages when it opens it, and
earlier pages when the user scrolls up (below, "Shorter history"); every
device's messages are paced, so a pong never waits behind a long history.
The versions since 15 are listed under "Versions". Version 15 (2026-11-27): other agents than Claude. A device
asks for the list of agents (`_plasmallm/agents`), opens a new tab with
one in a folder (`session/new` with `_meta.plasmallm.agent`), and brings a
tab to the front or closes it (`_plasmallm/show_tab`, `_plasmallm/close_tab`);
each of `tabs` says its `agentId` and has a `tabId` (below, "Other agents").
Version 14 (2026-11-26): the tablet's shared folder. The
agent copies files to and from TabDesk's TabDeskAgent folder, in chunks of
up to 1 MiB that pass through `mcp/message`, and devices get
`_plasmallm/tool_progress` while a copy runs (below, "The shared folder").
Version 13: `session/cancel` stops the turn of
any tab's chat, not only the front one's, e.g. the tab whose agent uses the
tablet. Version 12: a tablet call is the chat's that
made it, which can be a tab in the back, and says who is calling in
`_meta["dev.tabdesk/agent"]` (below, "Calls: `mcp/message`"). Version 11:
an agent's `person` can have a
`shirt` colour it chose; the companion shows the agent as a bar under the
feet instead (below, "The look an agent chose"). Version 10: each of `tabs`
has the look its agent chose for its pixel person, `person`. Version 9: each of `tabs` also says which agent
and model it runs, what the agent is doing and how full its context is, for
the companion's pixel people (below, "What each tab's agent is doing").
Version 8: `_plasmallm/state` lists every tab's
chat in `tabs`, so a companion knows which chats open without stopping a
working agent (below, "A chat another tab has"). Version 7: the answer to
`/remote-control` (the agent's text saying Remote Control is on or off)
comes with a `messageId` of its own (below, "The order of things").
Version 6: a message typed in
the Claude app is flagged `_meta.plasmallm.remote` (below, "From PlasmaLLM
to the phone"). Version 5: turns PlasmaLLM didn't send, such as a message from the Claude
app over Remote Control, are reported like any other turn (below, "The
order of things"). Version 4 is tabs in PlasmaLLM's window, with
`stillRunning` for a turn that goes on in a tab the devices no longer
follow. Version 3 is "A chat open in another Claude"; version 2, the
tablet, is described at the end.

## Connection

- PlasmaLLM listens on this computer's Tailscale IPv4 address, port **8766**
  by default (Settings → Phone access), when phone access is on.
- Only devices that `tailscale whois` says belong to the same Tailscale
  account as the computer get in. Others get HTTP 403. There is no token; a
  `?token=` or `Authorization` header is ignored.
- When Tailscale couldn't be asked about a device (it didn't answer in 10 s,
  or `tailscale whois` failed to run), the device gets HTTP 503 with
  `{error}` instead (version 36): it isn't known to be a stranger, so a
  companion tries again after a moment rather than saying it isn't allowed.
  Before version 36 this was a 403, which happened to the user's own phone
  after the window had been busy for a while.
- `GET /droidacp/folders?path=<folder>` lists folder names, the same as
  `acp-bridge.js`:
  `{path, parent, home, cwd, separator, folders, truncated}`. Without
  `path` it lists the home folder. A missing folder is a 404, and an
  unreadable one a 403, each with `{error, path}`.
- `GET /` answers `{name: "Plasma LLM", message}`.
- Any other request with `Upgrade: websocket` becomes the ACP connection:
  JSON-RPC 2.0, one message per text frame (as with `acp-bridge.js`).

## Two kinds of client

- A **plain ACP client** (any ACP client, or DroidACP without a PlasmaLLM
  profile) knows nothing of this protocol. Its first `session/new` joins the
  chat open in PlasmaLLM, so it works as a second screen unchanged.
- A **companion** says so in its `initialize` params:
  `_meta: {plasmallm: {protocol: 1}}` (the protocol version it speaks). It
  joins the open chat with `session/load` of the `sessionId` that
  `initialize` names, and its `session/new` always starts a new chat.

## ACP, as PlasmaLLM answers it

PlasmaLLM plays the agent towards the phone and passes things to its own
agent process. The phone is a second screen for the chat open in PlasmaLLM.

| Method | What PlasmaLLM does |
|---|---|
| `initialize` | Starts the agent if it isn't running, and answers once it is up and its chat is open, so `_meta.plasmallm` (below) names that chat. The answer is the agent's own `initialize` result, with `authMethods: []` (sign-in happens on the computer). |
| `authenticate` | Accepted (`{}`). |
| `session/new` | A plain client's **first** one, in the computer's folder, **joins the chat open in PlasmaLLM**: the chat's history comes as `session/update`s, then the answer. Otherwise it starts a new chat in PlasmaLLM (switching its folder if the `cwd` is another one). If a new chat is being started in that folder just then (by the computer or another device), it waits for that one and joins it. |
| `session/load` | The open chat: its history (from version 22 maybe only its last messages, see "Shorter history"), then the answer. Another chat: PlasmaLLM opens it (its window follows), then the same. If it can't, PlasmaLLM starts a new chat and the answer is an error (`open_failed`, naming the new chat). |
| `session/resume` | Like `session/load`, without the history. |
| `session/list` | Passed to the agent. |
| `session/prompt` | Shown in PlasmaLLM's window and sent, as if typed there. Answered with `{stopReason}` when the turn ends; `cancelled` if the chat is left mid-turn. Refused while a turn is running (from version 23 send `_session/steering` then) and for a chat that isn't the open one. |
| `_session/steering` | Version 23: a message while the agent works (see "A message while the agent works"). |
| `session/cancel` | Stops the turn (as a notification or a request). From version 13, of any tab's chat: a tab in the back keeps its place, and the devices stay on the chat they show. Before 13, only the front chat's (a notification for another was ignored, a request refused with `not_open_chat`, as it still is for a chat no tab has). |
| `session/set_mode` | Passed on; answered `{}`. |
| `session/set_config_option` | Passed on; answered `{configOptions}`. |
| `session/close` | The phone stops showing the chat; it stays open in PlasmaLLM. |
| `_plasmallm/agents` | Version 15: the agents a new tab can run (see "Other agents"). |
| `_plasmallm/show_tab`, `_plasmallm/close_tab` | Version 15: a tab to the front, or closed (see "Other agents"). |
| `_plasmallm/todo` | Version 17: a folder's to-do list, read only (see "The to-do list"). |
| `_plasmallm/break` | Version 19: a tab's pixel person to the break room or back (see "The break room"). |
| `_plasmallm/history` | Version 22: the page of the open chat's history before a cursor (see "Shorter history"). |
| `_plasmallm/put_file`, `_plasmallm/journal` | Version 31: a file saved into a chat's folder, and a folder's journal (see "Files and the journal"). |
| `_plasmallm/get_file`, `_plasmallm/list_files` | Version 33: a file of a chat's folder, and a folder's list (see "Files and the journal"). |
| anything else | Error `-32601` (`unsupported`). |

### Folders (`cwd`)

- An empty `cwd` means the folder open in PlasmaLLM.
- PlasmaLLM expands a leading `~` and cleans the path (`a/./b/../c` is
  `a/c`, no trailing `/`) before comparing it with its own folder; it
  doesn't resolve symlinks. So to open a chat from `session/list` without
  switching folders by mistake, pass the `cwd` that `session/list` (or
  `_meta.plasmallm`) gives for it.
- A folder that doesn't exist is refused (`no_folder`), unless
  `session/new` asks for it to be made (version 31, "Files and the
  journal").

### From PlasmaLLM to the phone

- `session/update`: everything the agent sends about the chat the phone
  shows, live. Prompts sent from the computer or another device also come as
  `user_message_chunk`s (a device isn't sent its own), all chunks of one
  prompt with the same `messageId`; the history has them with the same id.
  Should an agent echo a prompt back, PlasmaLLM drops the echo, so no
  device gets a prompt twice (Claude's adapter echoes none). Any other
  `user_message_chunk` during a turn is a message typed elsewhere, such as
  in the Claude app (version 5), and is shown.
- **A message typed in the Claude app** (version 6): each of its
  `user_message_chunk`s carries `update._meta.plasmallm.remote: true`,
  live and in the history on `session/load`. PlasmaLLM shows such a
  message in Claude's orange (`#d97757`), headed "You – remote message";
  DroidACP does the same. Prompts typed on the computer or sent by a device
  never carry it. PlasmaLLM remembers these messages by the agent's
  `messageId`, which stays the same in a reopened chat's history; a message
  that came before PlasmaLLM remembered them (before 6) isn't flagged.
  When the mode or the options change elsewhere, a `current_mode_update`
  or a `config_option_update` comes too; the latter carries the full
  option list, so it replaces what the phone has.
- `session/request_permission`: sent to the computer and every device
  showing the chat; the first answer counts. A device that joins while one
  is waiting is asked too. An answer that comes after another device
  answered is ignored, and so is an answer of `cancelled`: it never stops
  the turn (`session/cancel` does).
  When the agent's own options have no `allow_always` (Antigravity offers
  only Allow and Deny), PlasmaLLM adds its own after the agent's Allow
  (except for `restart_app`, which always asks before restarting and
  dropping devices):
  - `{"optionId": "plasmallm-allow-in-chat", "name": "Always allow note_send in this chat", "kind": "allow_always"}`
    (version 21, saved across restarts in version 35; chat rules unused
    for 30 days are dropped).
  - `{"optionId": "plasmallm-allow-in-project", "name": "Always allow note_send in this project", "kind": "allow_always"}`
    (version 35): offered when the chat has a project folder (not the home
    folder or `/`).
  Answered with either, PlasmaLLM tells the agent Allow and answers later
  requests for the same tool itself—in that chat, or in every chat of that
  agent in that project; those never reach the devices. For a command, the
  rule covers how it starts, and the option's name says so (`"Always allow
  git commit … in this chat"`); a command whose start would promise too much
  is offered only as written (`"Always allow this command in this chat"`),
  and a script written into the command gets neither option (since
  2026-12-09; the options and their ids are unchanged). A device shows both
  as plain options.
- Chat titles (`session/list`, `session_info_update`, `tabs[].title`) come
  without the `<system-reminder>` block PlasmaLLM sends with a new chat's
  first message to an agent that takes no ACP `systemPrompt` (2026-11-28,
  no new version): an agent may title a chat by its whole first message.

- **A tool's pictures** (version 16): a picture an agent put only in a
  tool call's `rawOutput` is added to its `content` too (see "Versions").
- **Pictures on the laptop** (version 18): a device can't open the
  laptop's files, so PlasmaLLM adds the pictures themselves (see
  "Versions"):
  - for a tool's `resource_link` to an image file, and for the files
    Claude's `SendUserFile` sends, to that tool call's `content`;
  - for image files an agent's reply names (as the window shows them),
    after the reply as `agent_message_chunk`s with `image` content and the
    reply's `messageId`.

History comes from what PlasmaLLM recorded of the chat. Streamed text is
merged into one chunk per message, and very long chats keep their newest
part. From version 22 a device can ask for only its last messages (see
"Shorter history").

### The order of things

- **Joining a chat** (`session/new` that joins, `session/load`): the
  history (version 22: or the latest state, then the last messages), then
  the answer, then any permission requests waiting, then
  `_plasmallm/turn` `started` if a turn is running, then `_plasmallm/state`.
  `session/resume` is the same without the history.
- **A turn sent from elsewhere** (the computer or another device):
  `_plasmallm/state` (`busy: true`), `_plasmallm/turn` `started`, the
  prompt's `user_message_chunk`s, the agent's updates, then
  `_plasmallm/state` (`busy: false`) and `_plasmallm/turn` `ended`.
- **Your own turn**: the same without your prompt's chunks, and the
  `session/prompt` answer comes between that last state and `ended`.
- **A turn from outside PlasmaLLM** (version 5): with Remote Control on
  (a switch in PlasmaLLM's message box options, or `/remote-control`
  typed), a message typed in the Claude app or at claude.ai/code goes to
  the agent directly, not through PlasmaLLM. Claude can also start a turn
  on its own, for example when a background task finishes. ACP v1 has no
  message for either, so PlasmaLLM goes by the agent's updates, and devices
  get the same as for a turn sent from elsewhere:
  - `_plasmallm/state` (`busy: true`), then `_plasmallm/turn` `started`,
    with `by: "user"` for a message from the Claude app and `"app"` for
    Claude's own;
  - the message's `user_message_chunk` (with the agent's `messageId`, not a
    `plasmallm-` one), the agent's updates, then `busy: false` and `ended`
    (`end_turn`, or `cancelled` after a Stop).
  The end is the agent's usage update for the turn's result. If none
  comes, two minutes without updates end it, unless a tool runs or an
  approval waits. Meanwhile prompts are refused with `busy`, as in any
  turn. Permission requests come to PlasmaLLM and the devices as in any
  turn (the Claude app may offer them too; the first answer counts).
  Before 5, devices saw only the updates, with the chat looking idle.
- **Remote Control's command** (version 7): `/remote-control` or
  `/remote-control off`, from PlasmaLLM's switch (a turn `by: "app"`, its
  command not sent to devices) or typed. The agent answers it without a
  model turn, with one or more `agent_message_chunk`s of text and no
  `messageId`; PlasmaLLM gives them one, `plasmallm-remote-control-<uuid>`,
  new for each command, so a device keeps the answer apart from the reply
  before it (the switch's command has no message of its own between them).
  PlasmaLLM's own chat shows a short notice instead of the answer.
- **A note from another tab's agent** (from 2026-11-25, no new version:
  nothing new is sent): the window's agents leave each other notes
  (note_send), and PlasmaLLM delivers one as a prompt of its own, a turn
  `by: "app"`. Its text starts `[Note from <tab>] ` or
  `[Notes from <tab>, <tab>] `, then PlasmaLLM's words to the agent, a
  blank line, and the notes. Notes are the agents' own: PlasmaLLM's chat
  leaves such a message out, unless the user turned on "Show the agents'
  notes in the chat", and a turn it starts doesn't notify. DroidACP hides it altogether (and posts no
  "finished" notification for its turn), keying on the two prefixes: keep
  them as they are, or change them only with a new version.
- **The tour for a new agent** (from 2026-11-27, no new version: nothing
  new is sent): an agent new to a project gets a short tour of PlasmaLLM
  once, as a prompt of its own after the chat's first turn, a turn
  `by: "app"`. Its text starts `[Welcome to Plasma LLM] `. PlasmaLLM's chat
  shows it as one line, "gave the agent a short tour" after the app's
  badge (below), which
  opens on a tap; a companion may do the same, keying on the prefix (kept
  as it is, or changed only with a new version).
- **Compacting the chat** (from 2026-11-28, no new version: nothing new is
  sent): after a turn that leaves the context past the user's setting, or
  when the agent asks (its `compact_after_turn` tool), PlasmaLLM sends the
  agent `/compact`, as the Remote Control switch does its command: a turn
  `by: "app"` whose message isn't sent to devices. Devices see the agent's
  updates: Claude's compaction is a `tool_call` with
  `_meta.claudeCode.toolName: "compact"`, whose completed update has
  `rawOutput {trigger: "manual" | "automatic", preTokens, postTokens,
  durationMs}` (`automatic` when Claude compacted by itself), then a
  `usage_update` with the smaller context and no `cost`. Its title is
  Claude's "Compact conversation"; PlasmaLLM's chat says "Compacted the
  chat: 300k → 15k tokens, in 1 min 16 s" instead, which a companion may
  copy. A reopened chat's history leaves out Claude's summary, which the
  agent replays as a user message starting "This session is being
  continued from a previous conversation", as it always has.
- **The agent's usage warning** (from 2026-12-01, no new version: nothing
  new is sent): at 80% of the chat's context or of the Claude plan,
  PlasmaLLM tells the agent once. During a turn it goes in by steering
  (`_meta.plasmallm.steered` on its `user_message_chunk`), as one text
  starting `[From Plasma LLM] This chat's context is at about ` or
  `[From Plasma LLM] The Claude plan's ` (when both are due, one text, the
  context's first). PlasmaLLM's chat folds it to one line of short facts,
  "told the agent: this chat is 92% full · the plan's week is
  at 85%" (the numbers from `, N% of the way to` and `The Claude plan's
  NAME is at N%`), which opens on a click; DroidACP folds it from 0.1.131,
  keying on those starts: keep them as they are, or change them only with
  a new version. Otherwise it goes with the next message to the agent, as
  a block of its own that devices aren't sent and the window doesn't show
  (it shows a notice, "Told the agent: …", folded the same way).
- **The code map's answer to a repeated search** (from 2026-12-01, no new
  version: nothing new is sent): when the agent searches a second time
  for a name the code map defines, PlasmaLLM steers the map's short
  answer into the turn, the same way, as one text starting `[From Plasma
  LLM] You searched for NAME again, so here is the code map's answer: `.
  PlasmaLLM's chat folds it to one line ("code_map's answer: NAME ·
  file.py:96 · 4 uses in 2 files") with what came of
  it, which it keeps to itself; DroidACP shows the whole text until it
  folds by that start too. Only during a turn: it's never sent later.
- **The reminder to look at several things at once** (from 2026-12-24, no
  new version: nothing new is sent): after three steps in a row that each
  read or searched one thing, PlasmaLLM steers a reminder into the turn,
  the same way, as one text starting `[From Plasma LLM] Your last 3 steps
  each looked at one thing. ` (the number may change). PlasmaLLM's chat
  folds it to "reminded the agent to look at several things at once";
  DroidACP shows the whole text until it folds by that start too.
- **How PlasmaLLM shows its own messages** (from 2026-12-01, no new
  version: nothing new is sent): a message the app sent the agent by
  itself is a turn `by: "app"` (wake_me's, the one after restart_app, the
  tour, notes, Remote Control's switch), or text steered into a turn. In
  a chat's history, where `by` isn't kept, its text tells: it starts
  `[From Plasma LLM] ` (the warnings, blast radius, the code map's answer,
  the scheduled restart's), `[Welcome to Plasma LLM] `, `Plasma LLM woke
  you, as you asked with wake_me` or `Plasma LLM restarted, as you asked
  with restart_app` (keep these starts as they are). PlasmaLLM's chat
  shows each with a pill-shaped "Plasma LLM" badge in the app's violet
  (`#a580e0`, its text `#1b1530`) and a violet border, never under "You",
  so the app never reads as the user or the agent; the user's purple
  (`#9b59b6`) stays for their own message sent while the agent worked.
  DroidACP may draw the same.
- **A message from the Claude app during a turn** (any turn): a
  `user_message_chunk` inside that turn, as the agent sends it.
- **The computer leaves a chat mid-turn** (a new chat, or another one
  opened): the running prompt is answered `{stopReason: "cancelled"}`, its
  permission requests are dropped (`_plasmallm/permission_resolved`), and
  every device hears `_plasmallm/turn` `ended` (`cancelled`) for the chat
  that was left, then `_plasmallm/state` for the new one.
- While PlasmaLLM switches or starts a chat, a `_plasmallm/state` may say
  `sessionId: ""` for a moment; the next one names the new chat.
- **Tabs** (version 4): PlasmaLLM's window can have several tabs, a project
  and an agent each. Devices before version 25 follow the tab in front, and
  another tab coming to the front is the computer leaving a chat, as above,
  with two differences (from 25 each device follows its own tab, and a
  laptop switch sends it only a state: see "Each device follows its own
  tab"):
  - the turn left isn't stopped: it goes on in its tab. Then the `ended`
    says `stillRunning: true`, and so does the prompt's answer
    (`_meta.plasmallm.stillRunning: true`), so a companion shows neither
    "stopped" nor "finished" for it;
  - the chat now open may be mid-turn, or waiting for an approval
    (`busy: true`). Its `_plasmallm/turn` `started` and approval requests
    come when the device opens it (`session/load` or `session/resume`), as
    when joining any chat.
- **A chat another tab has**: a `session/load` or `session/resume` of it
  brings that tab to the front (the devices hear the switch, as above), and
  the device joins the chat there. Any other chat opens in the tab in front,
  replacing its chat, as before tabs. From version 25 the front tab stays:
  the device follows that tab, and any other chat opens in its own tab or a
  new one in the back.
- **Which chats the tabs have** (version 8): `_plasmallm/state`'s `tabs`
  lists the window's tabs in order, each `{sessionId, cwd, title, busy,
  front}`; `front: true` marks the laptop's front tab, which devices before
  25 follow (the state's own `sessionId`; from 25 that's the device's own
  tab, `tabId`), and a `sessionId` is `""` while its tab starts. The Plasma
  widget, which has one chat, lists that one. So a companion can tell, before
  opening a chat, whether it stops anything:
  - a chat in `tabs` only brings its tab to the front: nothing stops, and a
    tab left mid-turn goes on (`stillRunning`, above);
  - any other chat, or `session/new`, replaces the front tab's chat: if that
    tab is `busy`, its turn is stopped (as in "The computer leaves a chat
    mid-turn"), so that's the case to warn about. From 25 nothing stops: a
    tab that's busy or used gets a new tab beside it.

  A state is sent whenever a tab's chat, folder, title or busy state
  changes, or a tab opens or closes.
- **What each tab's agent is doing** (version 9), for the companion's pixel
  people: each of `tabs` also has
  - `agent: {name, title}`, the agent's own `agentInfo` from `initialize`
    (`{"name": "@agentclientprotocol/claude-agent-acp", "title": "Claude
    Agent"}` for Claude); both `""` until the agent has started;
  - `model`, the name of the model chosen in the agent's model setting
    ("Opus 5.5"), left out when the agent has none;
  - `context`, how full the agent's context is, 0 to 100 (percent), left out
    until the agent has said its size;
  - `activity`, one word, and `detail`, what it's doing in a few words
    (at most 80 characters, often `""`). Out of a turn (`busy: false`):
    `starting`, `signin` (the agent needs a sign-in), `stopped`, `error`,
    `idle`, or `waiting` (idle with a `wake_me` set, so it wakes on its
    own). In a turn:
    - `thinking`, or `replying` once its answer is coming;
    - `permission`, waiting for an approval;
    - `stopping`, after the user pressed Stop;
    - a tool running, by its kind: `read`, `edit`, `delete`, `move`,
      `search`, `execute`, `fetch`, `think`, or `tool` for any other, with
      the tool's title in `detail` (an MCP tool as "tool · server");
    - `subagent`, while it has a helper agent working (Claude's Task);
    - `tablet`, using the tablet's tools, with the tablet's own title for
      the call in `detail` ("Read the screen");
    - `note`, sending a note to another tab's agent, with `detail` always
      `""`: a note's words stay between the agents.
    - `art` (2026-11-29, no new version: older companions draw it as
      `tool`), making art, by DroidACP's rule (`Activity.isArt`): an
      `edit` of a picture (`.png`, `.jpg`, `.jpeg`, `.gif`, `.webp`,
      `.svg`, `.bmp`, `.ico`) or of a `sprites.txt`, named in its
      locations, its arguments' `file_path`, `path` or `filePath`, or its
      title; a tool of no other kind named for making pictures
      (`generate_image`, `image_gen`, `create_image`, `text_to_image`,
      `edit_image`, in any case, with or without `_`, `-` or spaces); or
      `pixel_person`. Reading a picture stays `read`, and "Edit image.py"
      stays `edit`.

  A companion should draw a word it doesn't know as `tool` in a turn and
  `idle` out of one, since more may come without a new version. Changes to
  `activity`, `detail` or `context` alone go out at most once a second (the
  newest after that second), so a fast agent doesn't flood the link; a new
  agent or model, and the changes in the previous paragraph, go out at once.
- **The look an agent chose** (version 10): each agent designs its own
  pixel person once per project folder, with PlasmaLLM's `pixel_person` tool
  (from DroidACP's options in its `docs/PIXEL-PEOPLE.md`). Its tab then has
  `person: {skin, hair, haircolor, accessories, letter}`:
  - `skin`, `hair` and `haircolor`: one option id each; `haircolor` is left
    out when the agent chose `bald` without one;
  - `accessories`: zero to two ids, in the order chosen;
  - `letter`: `"A"` to `"Z"` or `"0"` to `"9"`, or `""` for none;
  - `shirt` (version 11): the shirt's colour, one of DroidACP's shirt ids
    (`red`, `orange`, `yellow`, `lime`, `green`, `teal`, `cyan`, `blue`,
    `navy`, `purple`, `pink`, `maroon`, `brown`, `grey`, `black`, `white`).
    Left out when the agent kept its agent's colour, or hasn't chosen one:
    then the shirt is the agent's colour, picked from `agent.name`, as
    before 11. From 11 the companion shows the agent as a bar under the
    feet.
  - `bottom` and `bottomcolor` (version 20): what's below the shirt,
    `pants`, `shorts`, `skirt` or `dress`, and its colour, `navy` or one
    of the shirt ids, `denim` or `khaki` (DroidACP's `bottom` sections and
    `option bottomcolor`). A dress is the shirt's colour, so `bottomcolor`
    doesn't show on one. Each is left out until the agent chooses it:
    then it's pants, in navy, as before 20.

  Version 20 also brings five accessories for the holidays: `santahat`,
  `antlers`, `earmuffs`, `partyhat` and `rednose`.

  `person` is left out until the agent has chosen, and again after the user
  lets it choose again (Settings → Pixel people). An agent
  that chose before shirts could be chosen may add a shirt once, later; the
  rest of its look stays. Since 2026-11-27 (no new version: the fields and
  their meanings are the same) an agent may also change `shirt`,
  `accessories` and `letter` once a day (from 20 `bottom` and
  `bottomcolor` too), with PlasmaLLM's `get_dressed`
  tool; `skin`, `hair` and `haircolor` stay, so draw `person` as it is in
  each state rather than keeping the first one. A state goes out at once when
  an agent chooses, adds a shirt or dresses, or the user lets one choose
  again. A companion should draw an id it doesn't know as its default for
  that part.
- **Its prompt cache** (version 26), for the meter in the agent's bar
  under its pixel person (TASKLIST item 60). A Claude tab has
  `cache: {coldAt, ttl, tokens}`, from the end of Claude Code's transcript
  for its chat:
  - `coldAt`: when its prompt cache goes cold, in milliseconds since the
    epoch (UTC). That's its last request's time plus `ttl`. The device
    counts down from it on its own clock, with no new states as the
    minutes pass.
  - `ttl`: how long the cache lasts after each request, in seconds: 3600 on
    a Claude plan, 300 with an API key.
  - `tokens`: the size of the chat that request sent (read from the cache,
    written to it, and new).

  `cache` is left out for agents other than Claude and before a chat's
  first request. After a compaction, until the next request (version 27),
  it has `coldAt` at the compaction's time, `tokens` 0 and
  `compacted: true`: that request sends only the summary, so there's
  nothing big to keep warm, and the meter shows it cold. (Version 26 left
  `cache` out then, so a companion drew the agent's plain bar, which looks
  like a full meter.) A state goes out
  when it changes, about 1.5 s after a turn ends. PlasmaLLM's window draws
  the meter as six blocks of 10 minutes over the top row of the bar, with
  the spent ones dark (`#3e3e46`), and the row iced (`#c8e6ff`) with frost
  above it once cold.

**The Claude plan's use** (version 28), for a device's usage bar:
`_plasmallm/state` has `plan: {session, sessionResetsAt, week, weekResetsAt}`,
the whole account's use of the Claude plan, as claude.ai's usage page shows
it:
- `session`: the 5-hour session's use, in percent (0–100, more when over);
- `week`: the week's, the same way;
- `sessionResetsAt`, `weekResetsAt`: when each starts again, in
  milliseconds since the epoch (UTC).

It's the same for every tab, so it isn't in `tabs`. PlasmaLLM has it from
the last Claude reply in any tab (Claude's adapter sends it in its
`usage_update`'s `_meta["_claude/rateLimit"]`, which a device following a
Claude tab also gets), so it's left out until a Claude agent has replied
since PlasmaLLM started, and a window it didn't report is left out. A state
goes out when a percentage or a reset time changes. Past its reset time, a
window's figure is out of date until the next Claude reply: a device can
show it as 0 from then on.

### Moving between chats

A companion can open any chat in any folder:
- `session/list {cwd}` lists a folder's chats, as the agent gives them;
- `session/load {sessionId, cwd}` opens one;
- `session/new {cwd}` starts one.

Before version 25, every device follows the tab in front, so opening a
chat from a phone moves the computer too. A chat another tab has only
brings that tab to the front: nothing below happens to the tab left, whose
chat stays open (see "A chat another tab has", and `tabs` from version 8).
Any other chat, or a new one, replaces the front tab's chat, as follows.
From 25 the computer stays, and the chat replaced is the one in the
device's own tab, only when nobody else uses it (see "Each device follows
its own tab"); what follows holds for that tab.

- **The chat left behind** is closed at the agent (`session/close`, which
  Claude's adapter supports). Each tab has one chat loaded, and nothing
  carries over from one to the next.
  - Switching makes no API call: the history comes from the agent's files.
  - The first prompt in a long chat reopened later can cost more, since
    the agent's prompt cache has expired by then.
- **Mid-turn:** the front tab's turn running is cancelled (see above), so
  ask the user first. A `wake_me` the agent set for the chat left behind is
  dropped.
- **Another folder:** the agent keeps running, and the computer's window
  follows:
  - the file tree, viewer, To do and Changes tabs show the new folder (the
    Changes list starts empty: it is kept per chat);
  - it becomes the window's saved folder and the first of its recent
    folders, so the computer opens there after a restart;
  - terminal tabs already open stay in their folder, and new tabs open in
    the new one;
  - PlasmaLLM's own tools for the agent (the to-do list and so on) then
    work in the new folder.
- **Chats started elsewhere,** such as Claude Code in a terminal in that
  folder, are listed and can be opened. One that another Claude still has
  open is refused first (below), so two Claude processes don't work on one
  chat unless the user chooses that.
- **A chat that's gone** (deleted, or never saved because it had no
  messages) is refused with `not_found`, and the computer stays on the chat
  it has. PlasmaLLM checks the agent's `session/list` for that folder
  before leaving the open chat. Before 2026-11-25 such a load ended in
  `open_failed`, with the computer on a new empty chat, so a companion that
  may meet an older PlasmaLLM should check `session/list` itself before
  opening a saved bookmark.
- **Titles:** `_plasmallm/state`'s `title` follows the open chat. It
  includes a title PlasmaLLM takes from the session list when the agent
  sent none, and may be empty for a moment while a chat opens. The agent's
  own `session_info_update` comes too, in `session/update`.
- A phone that stops showing a chat needn't send `session/close`.

### A chat open in another Claude

Since 2026-11-25 (version 3). Before opening a chat, PlasmaLLM checks
whether another Claude on the computer has it open, e.g. Claude Code in a
terminal, perhaps reached from the Claude app. Claude Code keeps a file per
running session, `~/.claude/sessions/<pid>.json`, which names its chat, says
whether it is idle or busy, and where it runs. That format is Claude Code's
own, so when it can't be read, nothing counts as open elsewhere. PlasmaLLM's
own Claudes don't count.

- **The refusal:** a `session/load` or `session/resume` of such a chat gets
  `open_elsewhere` (-32602), before anything on the computer changes. It
  goes to every client, whatever protocol it says. `error.data.plasmallm`:
  - `sessionId`: the chat the computer stays on (left out only when none is
    open), as with `open_failed`, so a companion that doesn't know this
    reason shows that chat again;
  - `requested`: the chat asked for;
  - `elsewhere`: `name` (the other Claude's name), `status` (`idle` or
    `busy`), `tmuxWindow` (its number in tmux's status bar, e.g. `"3"`; left
    out outside tmux, or when tmux can't say) and
    `remoteControl` (true when the Claude app can reach it too).
- **The retry:** the same request with `_meta.plasmallm.openElsewhere`:
  - `"anyway"` opens the chat here, and the other Claude keeps running: two
    processes on one chat, which the user chose;
  - `"close"` ends the other Claude (SIGTERM, as closing its terminal
    would, and only if it's still the same process), waits up to 10 seconds
    for it to exit, then opens the chat as usual. Meanwhile the request is
    pending, and another `session/new`, `load` or `resume` from that device
    gets `still_opening`. If it doesn't exit: `close_failed` (-32603), with
    the same data, and the computer stays where it was.
  - While the other Claude is busy, both are refused with `open_elsewhere`
    (status `busy`): a second Claude on a chat mid-turn would split the
    conversation. Try again once it has finished.
  - If the other Claude has gone by the retry, the chat just opens.
  - The flag applies to that one request, and is honoured from any client.
- **On the computer,** History asks the same: "Close It There and Open
  Here", "Open Here Anyway" (both only while it's idle), or Cancel. At
  start, a folder's last chat isn't reopened while another Claude has it: a
  new chat starts instead, saying why.

## Other agents (version 15)

PlasmaLLM's window can run other ACP agents than Claude: OpenAI's Codex,
GitHub Copilot's CLI and so on, from the ACP Registry
(agentclientprotocol.com), plus the user's own. **One agent per tab,
always**: the agents work together through notes between tabs. Claude stays
the default. The Plasma widget has one chat and no tabs, so none of this
applies there (`unsupported`).

**The list:** `_plasmallm/agents {}` answers

```json
{"defaultAgent": "claude-acp",
 "agents": [{"id": "claude-acp", "name": "Claude Agent", "kind": "default", "ready": true,
             "tested": true, "featured": true, "isDefault": true, "description": "…"},
            {"id": "codex-acp", "name": "Codex", "version": "2.12.1", "kind": "npx", "ready": true,
             "tested": true, "featured": true, "isDefault": false,
             "description": "ACP adapter for OpenAI's coding assistant",
             "website": "https://github.com/…", "icon": "https://cdn.agentclientprotocol.com/…svg"},
            {"id": "antigravity-acp", "name": "Google Antigravity", "kind": "binary", "ready": false,
             "why": "Google Antigravity is a download of its own, which Plasma LLM can't install yet. Installing its own “agy” command works too: Plasma LLM then runs that.", …}]}
```

- In the order to show: Claude, then `featured` (the agents being made to
  work here: Codex, GitHub Copilot, Google Antigravity), then the user's own
  (`kind: "command"`, from `~/.config/plasmallm/agents.json`), then the rest
  of the registry by name.
- `ready: false` means it can't start now, and `why` says why in a
  sentence: a binary download PlasmaLLM can't install yet, or a missing
  `npx` / `uvx` / command. Show those greyed out with `why`. Since
  2026-11-28 (no new version) a `binary` agent is `ready` when the user
  has installed its own program, which PlasmaLLM then runs (Antigravity's
  `agy acp`, or the download's program by name with the registry's
  arguments); its `why` says which program to install. `ready` is worked
  out anew for each answer, so ask again after installing one.
- `tested: true` only for agents tried with a real account here (Claude,
  Codex since 2026-11-27, Google Antigravity since 2026-11-28); the others
  may lack the sign-in, PlasmaLLM's tools or reopening chats.
- `kind`: `default` (Claude, with the laptop's setting), `npx` and `uvx`
  (downloaded on first start, at the registry's pinned version, so the
  first start can take a minute), `binary`, `command`.
- `icon` is the registry's SVG, for the device to fetch if it likes.
- The list can change (a fresher registry is fetched at most once a day,
  when a list is asked for); ask again when showing the picker.

**A new tab:** `session/new {cwd, mcpServers, _meta: {plasmallm: {agent:
"codex-acp"}}}`:
- PlasmaLLM opens a new tab in `cwd` (empty: the front tab's folder) with
  that agent, in front, and starts it with a new chat. The device joins it
  as with any `session/new`: the answer has the chat's `sessionId`, after
  the devices hear the switch (`_plasmallm/state`, the old front tab going
  on in the back as in "Tabs"). From version 25 the new tab opens in the
  back (empty `cwd`: the device's tab's folder), the device follows it, and
  the answer also has `newTab: true`.
- The answer's `_meta.plasmallm.tabId` names the tab (from version 15 every
  `session/new`, `load` and `resume` answer has it: the tab the chat is in).
- While it starts, the new tab is already in `tabs` (`sessionId: ""`,
  `activity: "starting"`, `front: true`), so a device can show "Starting
  Codex…" from its `agentId`.
- Without `agent`, `session/new` is as before: a new chat in the front tab.
- Errors, before a tab opens: `unknown_agent` (not in the list),
  `agent_unavailable` (`ready: false`, with `why` as the message),
  `no_folder`, `unsupported` (the widget), `still_opening`.
- Errors after the tab opened (it stays open on the computer, showing the
  problem; close it with `close_tab`): `sign_in_needed` (sign in on the
  computer, for now), `open_failed` (it couldn't start, e.g. "The agent
  exited (code 1)."), `agent_not_running`. Their
  `error.data.plasmallm.tabId` names that tab.
- Starting such an agent the first time downloads it, so the answer can
  take a while (the usual limit, 3 minutes).

**Tabs:** each of `_plasmallm/state`'s `tabs` also has
- `agentId`: its agent's id from the list (`claude-acp` for Claude);
- `tabId`: the tab's own id, also while it has no chat (`sessionId: ""`),
  as long as PlasmaLLM runs (a restart gives new ones);
- `tabletTools`: whether its chat has the tablet's tools. An agent that
  takes MCP servers only over stdio gets them through `plasmallm-mcp-bridge`;
  where that isn't installed it gets none (nor PlasmaLLM's own), so a
  device can say so before the user asks for the tablet there. False until
  the chat has started, and when the laptop's tablet setting is off.
- `apps` (version 34): the kinds of the apps whose tools its chat has, e.g.
  `["characters"]` (see "Version 34: apps' own tools"); `[]` until the chat
  has started.

**Show or close a tab:**
- `_plasmallm/show_tab {tabId}` brings that tab to the front (the devices
  follow, as for "A chat another tab has"). Answered `{}`, or `no_tab`. From
  version 25 it moves only the laptop: a device stays on its own tab, and
  loads that tab's chat to follow it too.
- `_plasmallm/close_tab {tabId, force?}` closes it. `busy` while its agent
  is working, unless `force: true` (ask the user first: the turn is cut);
  `last_tab` for the window's last tab; `no_tab`; `tab_not_closed` if the
  window didn't close it.

**History by agent:** `session/list` and `session/load` go to the agent of
the tab in front, as before. To list or open another agent's chats, bring
a tab with that agent to the front first (`show_tab`), or open one. From
version 25 they go to the agent of the device's own tab, and
`session/load` and `resume` take `_meta.plasmallm.agent`, which opens
another agent's chat in a new tab with that agent (see "Each device follows
its own tab"). A
loaded chat stays with its agent: Claude can't open Codex's chats. Each
agent keeps its own chats (Claude in `~/.claude`, Codex in `~/.codex`);
PlasmaLLM asks the agent, never reads those folders, and remembers each
agent's last chat per folder separately.

**An agent that stops before its first chat opened** (it couldn't start)
fails the requests waiting for it, and the devices stay connected. Once an
agent has had a chat, its stopping closes the connections, as before.

**Sign-in** happens on the computer for now: always in the user's own
browser or with a device code, never a built-in web view. Passing device
codes to a device may come later.

## The break room (version 19)

When the strip of pixel people fills up, the user can send a tab's person
to the break room at the strip's end (TASKLIST item 31,
designed by DroidACP and PlasmaLLM). Only where the person is shown
changes: the agent works on, and its tab keeps all its fields, activity
included. The window only; the widget's one chat has no room.

- **`onBreak: true`** on a tab in `_plasmallm/state`'s `tabs` while its
  person is in the room; left out otherwise.
- **`_plasmallm/break {tabId, onBreak}`** sends a tab's person there
  (`true`) or back (`false`). The answer is `{}`, then a fresh state to
  every device, the sender included. Errors: `no_tab` (no such tab),
  `invalid_params` (no `tabId`, or `onBreak` isn't a boolean),
  `unsupported` (the widget).
- **Coming back by itself:** PlasmaLLM ends a break, and sends a fresh
  state, when the tab's agent asks for an approval (any permission, the
  tablet's included), and when the tab *becomes* the front one: the user
  picks it in the window, or a device opens its chat (`session/load`) or
  shows it (`show_tab`). The front tab can be sent to the room too; it
  stays there until another tab has been in front. A turn ending or a note
  arriving doesn't end a break.
- **Kept across restarts:** `tabId`s change each run, so PlasmaLLM keeps
  the breaks in its own saved tab list, and a tab comes back still in the
  room.
- In the window, a right-click or a long press on a person offers "Take a
  Break"; the room, a box at the strip's end once someone is in it, shows
  how many and lists them when clicked; picking one brings it back. A room
  sprite from DroidACP's `sprites.txt` can replace its plain icon later.
- **Closing from the strip** (no new protocol): the room's list has ✕
  beside each person, and a person's menu offers "Close the Tab"; both
  close that tab (a working tab asks first, and the only tab offers
  neither). DroidACP 0.1.139 does the same with `_plasmallm/close_tab`
  (version 15), never for the device's own tab.

## The to-do list (version 17)

A project's to-do list is `TASKLIST.md` in its folder, the file PlasmaLLM's
To do tab shows and its agents keep with `todo_add` and `todo_done`. A
device can read it (DroidACP's idea; ticking and adding from a
device may come later, as another version). Only that file, in any folder
`session/new` would accept.

**`_plasmallm/todo {cwd?}`**: no `cwd` (or an empty one) means the folder
open in PlasmaLLM. The answer:

```json
{"cwd": "/home/me/project", "path": "/home/me/project/TASKLIST.md", "exists": true,
 "modified": "2026-11-27T21:50:12-05:00",
 "rows": [{"heading": true, "level": 2, "text": "Phone"},
          {"done": false, "text": "Show the list\non the phone", "section": "Phone", "line": 6}],
 "markdown": "# To do\n\n## Phone\n…"}
```

- `rows` are read as the To do tab reads them (src/todolist.cpp), so both
  apps agree on the format:
  - Headings are `##` and deeper only; `level` is the number of `#`. The
    `# …` title and other lines aren't rows, only in `markdown`.
  - An item is a line starting `- ` or `* `, ticked (`done`) when it
    starts `[x]`. Its `text` is Markdown: the first line without the box,
    then the lines indented under it, dedented.
  - `section` is the heading above the item, null before any.
  - `line` is the item's first line in the file, from 1. With `text`, it
    names the item for a later version's ticking.
  - Nothing inside a fenced code block is a row.
- `modified`: the file's time, ISO 8601 with the UTC offset.
- `markdown`: the file as it is.
- With no `TASKLIST.md` in the folder: `exists: false`, `modified: null`,
  no rows and `markdown: ""`.
- Errors: `no_folder`, `too_big` (over 256 KB) and `unreadable`.

**`_plasmallm/todo_changed {cwd}`**: sent when a list the device read on
this connection changes (the latest 8 folders it read), whoever changed it:
an agent's tool, the user's editor, another device. Also when the list is
made or deleted. A device that shows it asks again. Changes come about 0.3 s
after the file settles; another file in the folder changing sends nothing.

## Files and the journal (versions 31 and 33)

For a companion app that keeps a folder for each thing it works on (the
user's idea, 2026-12-05: one folder a character, with notes, session logs
and pictures from the phone). A device could already ask the agent to
write files; these save what the agent can't, such as a picture it has
only seen, and show what the agents wrote in the project's journal.

Files go both ways over this connection only, never through the agent: an
agent reading or writing a file for a device would spend its tokens on it
(the user's rule). So a device asks the agent to save something, then
fetches it with `get_file` itself.

All three file methods take a `path` relative to the device's tab's folder,
or absolute (`~` is expanded), and only inside the folder of a chat open in
one of PlasmaLLM's tabs, or a folder in it. Never a hidden file or folder (a
part starting with a dot below the chat's folder: `.git`, `.claude`,
`.env`), and never through a link that leads out of the chat's folder or
into a hidden one (from version 33; in version 31 `put_file` checked only
the links leading out).

**`_plasmallm/put_file {path, data, overwrite?}`** saves a file:
- `path`: as above; missing folders are made.
- `data`: the file's bytes in base64, at most 32 MB.
- `overwrite: true` replaces a file that's there; without it, that's an
  error.
- The answer: `{"path": "/home/me/Characters/Ayla/shot.png", "bytes": 48213,
  "replaced": false}`. The computer's log notes which device saved what.
- Errors: `invalid_params` (no path, data that isn't base64, a folder's
  path), `no_folder` (a relative path with no chat open), `outside_folder`,
  `hidden_path`, `exists`, `too_big` and `unwritable`.

**`_plasmallm/get_file {path, offset?, length?}`** (version 33) sends a
file:

```json
{"path": "/home/me/Characters/Ayla/logs/session-3.md", "bytes": 4210,
 "modified": "2026-12-05T19:31:07.204Z", "offset": 0, "data": "IyBTZXNzaW9uIDMK…"}
```

- `data`: the file's bytes in base64; `bytes` is the whole file's size, and
  `modified` when it last changed (UTC).
- A whole file is at most 32 MB. `offset` and `length` (in bytes, `length`
  at most 32 MB) ask for a part, of any file: a part past the end stops at
  the end. A device whose WebSocket takes only small messages asks in parts;
  when `modified` changes between parts, the file changed: start again.
- The computer's log notes which device copied what (once a file, at
  offset 0).
- Errors: `invalid_params` (no path, a folder's path, an offset past the end
  or a bad `offset` or `length`), `no_folder` (a relative path with no chat
  open), `outside_folder`, `hidden_path`, `not_found`, `too_big` (a whole
  file over 32 MB: ask in parts) and `unreadable`.

**`_plasmallm/list_files {path?, recursive?}`** (version 33) lists a
folder: no `path` (or an empty one) means the device's tab's folder.

```json
{"path": "/home/me/Characters/Ayla", "truncated": false,
 "entries": [{"name": "logs", "type": "folder", "modified": "2026-12-05T19:31:07.204Z"},
             {"name": "notes.md", "type": "file", "bytes": 812, "modified": "2026-12-05T18:02:44.019Z"}]}
```

- By name, without hidden files and folders, or links leading out of the
  chat's folder or into a hidden one; `bytes` for files only. A link to a
  file or folder in the chat's folder is listed as what it leads to.
- `recursive: true` adds what's in the folders, after the folder's own
  entries, named from the folder asked for (`logs/session-3.md`); links to
  folders aren't followed into.
- At most 2000 entries; `truncated: true` when there were more.
- To see what's new, compare `modified` and `bytes` with the last list, and
  fetch only the files that changed.
- Errors: `invalid_params` (a file's path), `no_folder`, `outside_folder`,
  `hidden_path`, `not_found` and `unreadable`.

**`_plasmallm/journal {cwd?, limit?}`** reads a folder's project journal,
the one the agents keep with `journal_write` and the Journal side tab
shows: no `cwd` (or an empty one) means the device's tab's folder. The
answer, newest first, at most `limit` entries (default 20, up to 100):

```json
{"cwd": "/home/me/Characters/Ayla", "project": "Ayla", "total": 12,
 "entries": [{"day": "2026-12-05", "time": "17:31", "source": "tab Ayla · Claude",
              "chatId": "62c2166b-…", "text": "**Where I am:** …"}]}
```

- `text` is Markdown, as written; `chatId` is null when unknown. A folder
  with no journal has no entries.
- Errors: `no_folder`.

**`session/new` with `_meta.plasmallm.createFolder: true`** makes the
chat's folder (`cwd`) when it isn't there, with the folders above it, if it
is inside the home folder and not in a hidden one. Otherwise the answer is
`no_folder`, saying why, and nothing is made.

## A message while the agent works (version 23)

TASKLIST item 41: the user can write to the agent while
it works, from the computer or a device, as with Claude's own apps. Claude's
adapter takes such a message into the running turn (ACP's steering
extension, `_session/steering`); the agent reads it before its next step.
It cuts short a reply being written, moves a running command to the
background, and waits while a permission request is open. For an agent
that can't take it (no `_meta.steering.supported` in its `initialize`),
PlasmaLLM keeps it and sends it when the turn ends.

**Sending** (a device, while the open chat's turn runs, `busy: true`):

```json
{"jsonrpc": "2.0", "id": 7, "method": "_session/steering",
 "params": {"sessionId": "…", "prompt": [{"type": "text", "text": "Also check the docs"}]}}
```

The same method and params as ACP's steering, so a companion talking to
Claude's adapter directly can send the same. Content blocks as in
`session/prompt` (text, pictures). The answer, `{outcome}`:

- `injected`: it went into the running turn.
- `waiting`: the agent can't take it during a turn; PlasmaLLM sends it when
  the turn ends (with any others waiting, as one prompt), unless the user
  drops it on the computer first. Then every device, the sender too, gets
  it as the prompt of a turn from elsewhere. So show it as waiting until
  the turn ends, and let that prompt replace it.
- `started`: the turn ended on the way, so it went as the prompt of a new
  turn (`_plasmallm/turn` `started` follows; no `session/prompt` answer, as
  the device didn't send one).
- `promptRequired` (with `reason: "noRunningTurn"`): no turn was running
  when it came; send it with `session/prompt` instead. As ACP's steering
  answers it.

Errors as for `session/prompt` (`not_open_chat`, `invalid_params` for an
empty prompt).

**Showing it** (every screen but the sender's, live and in the history):
its `user_message_chunk`s carry `update._meta.plasmallm.steered: true` and
a `messageId` of PlasmaLLM's (`plasmallm-<uuid>`), all chunks of one
message the same. PlasmaLLM's window shows it in purple, `#9b59b6`, headed
"You – while it worked", where it was sent (the agent's words before it
above, those after it below); DroidACP does the same. A message typed on
the computer during a turn comes the same way. A message that waited and
went when the turn ended is an ordinary prompt, unmarked. In a reopened
chat's history PlasmaLLM finds these messages by their words, as the
agent's own history doesn't mark them.

## Shorter history (version 22)

A long chat's whole history can be tens of megabytes, which takes minutes
to come over mobile data (TASKLIST item 34, designed with
DroidACP). So a device can ask for only the last messages, and for earlier
pages when the user scrolls up.

**Asking:** `session/load` (or a `session/new` that joins the open chat)
with `_meta.plasmallm.history`:

- a number N (1 to 100000): the last N messages, and later pages of about
  N each;
- `"all"`: the entire conversation, as before, with its size up front;
- left out (or anything else): the entire conversation exactly as before
  22, with nothing added to the answer. A device that doesn't say sees no
  change.

The choice holds for that connection until its next `session/load`.
`session/resume` sends no history, as before.

**Pages are whole turns.** A page is cut only before a user's message, so
no tool update loses its tool call and no reply its prompt. N counts the
user's messages and the agent's replies, one each however many chunks they
have (one `messageId`); tool calls, thoughts and plans come with their
turn, uncounted. So a page can have a few more than N. A page also stops
at about 4 MB, but always holds at least one whole turn.

**The last N messages:**

1. First, the latest state from before the cut, in the order it came, so
   the device shows the chat as it is: each plan's last `plan` update (per
   plan id, leaving out plans removed since), and the last
   `available_commands_update`, `current_mode_update`,
   `config_option_update`, `session_info_update` (the title) and
   `usage_update` (the context bar). Those that never came are left out.
2. Then the page's updates, as `session/update`s like any history.
3. Then the answer, whose `_meta.plasmallm.history` is
   `{"earlier": 110, "before": "3:2214"}`: how many messages come before
   the first one sent (0 when it's all there, for "Load earlier (110
   more)"), and `before`, a cursor the device only echoes back (no
   `before` when `earlier` is 0).

**Earlier pages:** `_plasmallm/history {sessionId, before}`, with the open
chat's `sessionId` and the latest `before`:

1. The page's updates come as `session/update`s, each marked
   `update._meta.plasmallm.earlier: true` (beside `remote`), so the device
   keeps them apart from live ones and never takes a hold (🛑) from them.
   Its messages, thoughts and tool calls go in their place above what the
   device has; its plans and state updates (commands, mode, options, title,
   usage) are older than the device's, so it doesn't apply them (DroidACP,
   which shows a plan as the chat's current state).
2. Then the answer, `{"earlier": 60, "before": "3:1730"}` the same way;
   `{"earlier": 0}` after the chat's first page.

Never in the answer itself: one big frame could hold a pong past a
device's timeout (OkHttp's is 20 s). A cursor stays right while the chat
goes on, and when a very long chat's oldest part is dropped (then the
pages simply end sooner). It's refused with `not_found` when it's from
another chat or an earlier opening of one (the computer opened another
chat in between), for a chat that isn't the one open, and while a chat is
still being loaded: the device then opens the chat again.

**The entire conversation** (`"all"`): the history as before, with the
first update carrying `update._meta.plasmallm.history.total`, the number
of messages, for "Opening the chat… 340 of 1,200 messages". The answer's
`_meta.plasmallm.history` is `{"earlier": 0, "total": 1200}`.

**Pacing**, for every device whatever it asked: each connection has one
queue for everything PlasmaLLM sends it (history, live updates, approvals,
state, answers), in order. The next message goes only once less than
256 KB is still waiting to be sent on the connection, so a ping's pong
never waits behind tens of megabytes (DroidACP found a 104 MB chat looping
on the tablet over mobile data). A WebSocket ping is answered by the
connection itself, outside the queue, so its pong waits behind at most
those 256 KB.

## blast_radius's card (version 24)

TASKLIST item 50, designed with DroidACP: when an agent's
turn ends, PlasmaLLM checks what its code changes may have broken
(docs/blast-radius.md). When something is found, the window shows a card:
each finding in the user's format, `file > name > line - reason (how)`, its
place opening the file at that line, and a "Not a problem" button (with
Undo), kept per project folder so that finding isn't shown or told to the
agent again. Devices get the same card. Nothing comes for "No issues found
for blast radius" (that's a line only the window shows) or for a turn that
changed no code.

**`_plasmallm/blast`** (a notification), to the devices following the chat,
when the window's card is added:

```json
{"sessionId": "…", "id": "plasmallm-blast-6f1c…",
 "text": "blast radius has found:\nmain.py > load > 3 - load() was renamed to reload in lib.py; this still says load (by name)\nChanged: 1 file. The most used of them: lib.py (used by 1 file).",
 "told": "told",
 "findings": [{"rel": "main.py", "line": 3, "name": "load",
               "reason": "load() was renamed to reload in lib.py; this still says load",
               "how": "by name", "key": "main.py\nload\nload() was renamed to reload in lib.py; this still says load",
               "notAProblem": false,
               "code": {"first": 1, "lines": ["from lib import load", "", "print(load('x'))"]}}]}
```

- `text`: the report as the window has it. Its first line is the heading,
  then one line per finding in `findings` order, then the rest: `(and 12
  more: …)`, `(rust-analyzer showed 2 more were fine.)`, and the last line,
  `Changed: …`. A card shows the lines after the findings under them.
- `told`: whether the agent was told: `told`; or why not: `me` (the
  setting "tell only me"), `known` (it heard of all of these before in this
  chat), `once` (it already heard from blast radius since the user's last
  message). The window says it in words under the heading.
- `findings`: `rel` is the file in the project folder, `line` counts from
  1, `how` is `by name` (matched by names, so it may be wrong) or a
  language server's name. No computer paths: a device can't open them.
- `code`: the finding's line and up to 2 on each side, from the file as it
  was when the card was made, each line cut to 200 characters (then ending
  in `…`); `first` is the first one's number. A device shows these when
  the place is tapped. Missing when the file can't be read or is shorter.
- `key` names the finding: the file, the name and the reason, joined with
  `\n` (`rel + "\n" + name + "\n" + reason`), without the line, so the
  same finding after the code around it moved has the same key. Its meaning
  won't change. A card made from the message to the agent (below) can build
  it from the message's lines.
- `notAProblem`: marked as not a problem, on the computer or a device.
- **When:** after the turn's `_plasmallm/turn` `ended`, and before the turn
  of the message to the agent, if it's told (`_plasmallm/turn` `started`
  with `by: "app"`).
- **In the history**, at its place, for a device on 24 that opens or joins
  the chat later, with `notAProblem` as it is then. In an earlier page
  (`_plasmallm/history`), it's marked `_meta.plasmallm.earlier: true` in
  its params, as the updates are. Kept only while the chat is open in
  PlasmaLLM: a chat reopened from the agent's own history has no cards.
- **The message to the agent** (when `told` is `told`) is an ordinary turn
  from the app, whose prompt starts `[From Plasma LLM] Plasma LLM checks
  what each of your turns changed (blast_radius)` and lists the findings as
  `- file > name > line - reason (how)`, then the other lines. The window
  folds it to one line under the card, "told the agent what blast radius
  found" after the app's badge. A device without the card (before 24, or in a
  reopened chat) can draw one from those lines.

**`_plasmallm/blast_not_a_problem {sessionId, key, notAProblem}`** (a
request): does what the window's button does, for the chat `sessionId`
(the one open, or another tab's): `notAProblem` true (the default) marks
it, false takes it back. Kept per project folder, so it holds in every chat
there. The answer is `{}`, after the `blast_marked` it causes. Errors:
`invalid_params` (no `sessionId` or `key`, or a `notAProblem` that isn't
true or false), `not_open_chat` (no tab has that chat), `no_folder` (the
chat has no project folder: its folder is the home folder or `/`).

**`_plasmallm/blast_marked {sessionId, cwd, key, notAProblem}`** (a
notification), to every device on 24 following a chat in that project
folder (`cwd`), the sender too, whenever a finding is marked or taken back,
on the computer or a device. A device marks every finding with that `key`
on its cards.

## Each device follows its own tab (version 25)

So the laptop and a phone can show two chats at once (TASKLIST item 60; designed with DroidACP in
[device-own-tab.md](device-own-tab.md)). Only when
both ends say 25 or more. A device on 24 or less, and a plain ACP client,
gets everything as before: it follows the tab in front.

**Its own tab.** A device on 25 follows a tab: the front tab when it
connects (`initialize` names it in `tabId`), then the tab of the chat it last
opened. It moves only when it opens another chat, or when its tab closes. The
laptop switching tabs, `_plasmallm/show_tab`, or an older device moving the
front tab sends it only a `_plasmallm/state` (`tabs[].front` changes); its
chat, prompt, turn and approvals go on. Only three things move the laptop's
front tab: the laptop itself, a device on 24 or less, and `show_tab`.

**Opening a chat** (`session/load`, `session/resume`, `session/new`):
- **A chat a tab has:** the device follows that tab and joins the chat there.
  The front tab stays. If that tab's agent had stopped, this starts it again.
- **A chat no tab has, or a new chat,** replaces the chat in the device's own
  tab only when nobody else is using that tab: it isn't in front on the
  laptop (for a new chat with `sameTab`, version 32, it may be), no other
  device follows it, and its agent isn't working or opening
  a chat. Otherwise the chat opens in a **new tab at the end, in the back**,
  with the same agent, and the device follows that tab. Nothing stops and
  the laptop doesn't change, so there's no need to warn before opening
  (version 8's case).
- **Another agent's chat:** `session/load` and `session/resume` take
  `_meta.plasmallm.agent` too (as `session/new` has since version 15). When
  it names another agent than the device's tab's, a chat no tab has opens in
  a new tab in the back with that agent, since a Claude chat can't open in a
  Codex tab. `session/new` with `agent` always opens a new tab, now in the
  back.
- **`cwd`:** as asked; empty means the device's tab's folder.
- **The answer's** `_meta.plasmallm` has `tabId` (the tab the chat is in, as
  since 15) and, new, **`newTab: true`** when a tab was opened for it, so a
  device can say "opened in a new tab on the computer". An error after such a
  tab opened has `error.data.plasmallm.tabId`, as in version 15.
- **Tabs opened for devices** are like any other: saved, back after a
  restart, closed on the laptop or with `close_tab`. PlasmaLLM never closes
  them by itself.
- **`declareOnly`** (the tablet offering itself again, version 2) for a chat
  in another tab than its own: `not_open_chat`, naming its own tab's chat.

**To its own tab:** `session/prompt`, `_session/steering`,
`session/set_mode`, `session/set_config_option`, `_plasmallm/history`,
`session/list` (that tab's agent's chats), `_plasmallm/todo` without `cwd`
(that tab's folder) and the `not_found` check. Another chat than its tab's
gets `not_open_chat`, naming its tab's chat. `session/cancel` still stops
any tab's turn (13), and `blast_not_a_problem` takes any tab's chat (24).

**`_plasmallm/state`** is each device's own:
- `sessionId`, `cwd`, `title`, `busy`: its own tab's chat, still "the chat
  this screen shows";
- new **`tabId`**: its own tab;
- `tabs[].front` is still the laptop's front tab;
- new **`tabs[].devices`**: how many devices follow that tab, this one
  included (devices on 24 or less count on the front tab). With `front` and
  `busy`, a device can tell beforehand whether a new chat replaces its tab's
  or opens a tab.

```json
{"sessionId": "b-chat", "cwd": "/home/me/beta", "title": "Fix the build", "busy": false,
 "tabletTools": true, "tabId": "5d0e77a1",
 "tabs": [{"tabId": "3f9a2c1e", "sessionId": "a-chat", "front": true,  "busy": true,  "devices": 0, …},
          {"tabId": "5d0e77a1", "sessionId": "b-chat", "front": false, "busy": false, "devices": 1, …}]}
```

A state also goes out when a device starts or stops following a tab.

**Turns and updates:**
- A tab's chat streams to the devices following that tab: `session/update`,
  mode and option changes, blast_radius cards, approvals.
- **`_plasmallm/turn`** `started` and `ended` of **every** tab's chat go to
  every device on 25, with a new `tabId` (and the `sessionId`, as always). A
  device shows only its own chat's; the others serve notifications ("the
  agent in beta finished") and the tablet after a Stop.
- **`stillRunning`** only when the device itself left a chat mid-turn by
  opening another: its prompt is answered `cancelled` with
  `_meta.plasmallm.stillRunning: true`, and it gets `ended` with
  `stillRunning`, as before. The real `ended` comes later, as another tab's
  turn.

**Approvals** go to the devices following the chat concerned, whichever tab
it's in, and answers go back to that tab. A device that moves to another
tab gets `permission_resolved` for the requests waiting in the tab it left;
following that tab again brings them again, as joining any chat does.

**Its tab changes under it:**
- **The laptop opens another chat in it:** as "The computer leaves a chat
  mid-turn" (above): the turn stops, the device gets `ended` (`cancelled`),
  then a state naming the new chat, which it loads.
- **Its tab closes** (on the laptop, or another device's `close_tab`): the
  device follows the front tab. A `session/load` still waiting there fails
  with `open_failed` ("The tab closed on the computer.", with `tabId`). Its
  approvals there are settled (`permission_resolved`). A prompt there is
  answered `cancelled`, and every device on 25 gets `ended` (`cancelled`)
  with that tab's `tabId`, both without `stillRunning`, since the agent
  stopped with its tab. Then a state names the front tab's chat, and the old
  `tabId` is gone from `tabs`, so the device can say "the tab you were on was
  closed on the computer" and load the chat it now follows.
- **Its tab's agent stops** (it exits or crashes): only the connections of
  the devices following that tab close (code 1001); the others stay. Opening
  its chat again starts the agent again.

**The tablet's connection** (the one that offered a tablet, version 2), on 25:
- **`_plasmallm/person_message {sessionId, tabId, text}`** (new), for the
  hold: the text of each message a person sends in a chat the tablet doesn't
  show, typed on the laptop, from another device, while the agent works
  (`_session/steering`), or in the Claude app. `text` is the message's text
  blocks, joined with a blank line. Never PlasmaLLM's own messages (notes,
  `wake_me`, the message after a restart), never a history replay, and never
  for the chat the tablet shows, whose `user_message_chunk` it has already,
  so one 🛑 isn't handled twice. DroidACP checks it as it checks a
  `user_message_chunk`, for the hold and "let the tablet go on".
  ```json
  {"jsonrpc": "2.0", "method": "_plasmallm/person_message",
   "params": {"sessionId": "b-chat", "tabId": "5d0e77a1", "text": "🛑 stop the tablet"}}
  ```
- **A tablet action's approval** in a tab the tablet doesn't follow: the
  tablet's connection gets `permission_elsewhere` (reason `driven_device`,
  when the laptop's setting is on, as in version 2), then
  `permission_resolved` when it's answered, so the person at the tablet
  knows one waits. It isn't asked itself. In its own tab, as before.
- Calls don't change: a call is its tab's (12) and goes to the tablet
  whatever the tablet follows.

**Mixed versions:** a device on 25 never moves the front tab or changes
another tab's chat, so a device on 24 or less only sees new tabs in `tabs`.
A device on 24 or less moving the front tab, or replacing its chat, reaches
a device on 25 only when it follows that tab, as a chat change in its tab.
A tablet on 24 with a phone on 25 misses a 🛑 typed on the phone in a tab the
tablet doesn't show, until both are updated (the user accepted this).

**The Plasma widget** has one chat and no tabs: a device on 25 follows that
chat, as before.

**After a restart** the tabs have new ids. A device that reconnects should
load the chat it showed by `sessionId` only if a tab still has it (in
`tabs`), and otherwise follow the front tab, so a tab closed on the laptop
doesn't come back.

## Messages to other tabs: /all and /msg (version 29)

The user's idea (2026-12-03): one message to some of the window's tabs,
typed as `/msg plasmaLLM DroidACP please pull`, as `/all` sends one to every
tab. PlasmaLLM does the sending, for the window's message box and a
device's alike:

- **The tabs' names:** each of `_plasmallm/state`'s `tabs` has `name`, its
  name for `/msg` and the agents' notes: the project folder's name, with
  " 2", " 3"… for more tabs on folders of that name ("plasmaLLM 2"). Only in
  the window, where the tabs are.
- **The commands:** in the window, the `available_commands_update` a device
  gets starts with PlasmaLLM's own `all` ("Send this message to every
  tab's agent") and `msg` ("Send this message to the tabs you name", with
  `input.hint` "tab names, then the message"), before the agent's. A device
  that suggests commands shows them with no change.
- **Sending:** a `session/prompt` whose first block is text starting
  `/all ` or `/msg ` isn't given to that tab's agent. PlasmaLLM reads the
  names after `/msg`, in any case, the longest names first (so
  "plasmaLLM 2" isn't "plasmaLLM" and a message starting "2"); the first
  word that isn't a tab's name starts the message, and a colon ends the
  names early (`/msg godotproj: Kognit finished`). The tab the device follows
  gets it too when named. Each named tab's agent (every tab's, for `/all`)
  gets it as the user's own message, now when idle, else when its turn
  ends (kept up to a day). The chat of the tab it was sent from says who
  got it, in the window. The answer comes at once:
  `{stopReason: "end_turn", _meta: {plasmallm: {sent: {to, later, text}}}}`,
  with `to` the tabs that got it now, `later` the working ones, and `text`
  what PlasmaLLM's chat says ("Sent to plasmaLLM and DroidACP.", or
  "Sent to plasmaLLM. DroidACP is working: it gets it when its turn
  ends."). A device can show `text` in place of the message it typed, as
  the window does. Nothing is sent, and the answer is an error, for a name
  that is no tab's or no name (`unknown_tab`; the message names the tabs),
  nothing after the names, or blocks other than the text
  (`invalid_params`), and in the widget, which has one chat; the reason is
  in `error.data.plasmallm.reason`, as for every error.
- **While a turn works:** send `/all` and `/msg` as a plain
  `session/prompt` even while the tab works or this device's own prompt
  runs: it's taken then too, never refused as `busy`, since it starts no
  turn in that tab. `_session/steering` (version 23) would give the text
  to the agent as it is.
- **Only the sender is told:** the "Sent to…" line goes to the device in
  its answer and into the window's chat as a notice, never as a
  `session/update`, so the device that sent it shows it once, and other
  devices following that tab don't see it.
- **How it arrives:** the agent reads it with the tabs before it:
  `[To all tabs] message` or `[To tabs: plasmaLLM, DroidACP] message`. Its
  `user_message_chunk` (live, in the history and in a chat's replay) has
  `update._meta.plasmallm.to`: `{all: true}` or
  `{tabs: ["plasmaLLM", "DroidACP"]}`. With it, a device shows the text
  after the first `"] "` under a heading ("You – to plasmaLLM, DroidACP",
  as the window does) instead of the bracket.

## The agent's suggested switch of model (version 30)

TASKLIST item 68 (sketch B), agreed with DroidACP on
2026-12-04: the agent can suggest going on with another model and effort
after a compaction (`compact_after_turn` with `model`, `effort`, `why`).
The window shows a card: "Compact now and switch", "Switch at the next
compaction", "Keep …". Nothing changes until the user picks; once approved,
the switch is made when the turn with the next compaction ends, through
`session/set_config_option` (the model, then the effort), so a device's
model menu follows it as for any change. Devices on 30 get the same card
and can answer it. The computer never waits on a device: an older one just
doesn't see the card.

**`_plasmallm/model_switch`** (a notification), to the devices following
that chat, when the card is added and whenever its state changes:

```json
{"sessionId": "…", "key": "switch-1", "agent": "Claude Agent",
 "model": "Sonnet 5.5", "effort": "Medium", "target": "Sonnet 5.5 at Medium",
 "current": "Opus 5.5 at Xhigh", "why": "The rest is renaming.", "tokens": 122000,
 "state": "ask", "outcome": ""}
```

- `key` names the card within the chat; a newer card has a new key.
- `model` and `effort` are the names in the agent's menus; `effort` is `""`
  when the suggestion names none or the agent has no effort setting, and
  `target` and `current` are then just the model. A device shows `target`
  and `current` as given, not its own wording from `model` and `effort`.
- `why`: the agent's reason, up to 400 characters, or `""`.
- `tokens`: the chat's context when the card was made, for the note
  "Switching now would read the whole chat again (122k tokens) at full
  price; after compacting, only its summary"; 0 when unknown (no note).
- `state`: `ask` (the three buttons); `compacting` (the user chose "now":
  compacting when the turn ends, then switching), `waiting` (the user chose
  "later": at the next compaction, with a Cancel, which answers `keep`),
  `switching` (the requests are out); and the final ones, `done`, `kept`,
  `replaced` (a newer suggestion took its place), `failed`. At most one
  card per chat isn't final: a newer suggestion replaces one at `ask`,
  `compacting` or `waiting`, and one made while `switching` is refused.
- `outcome`: for a final state, the computer's words, shown as they are
  ("Switched to Sonnet 5.5 at Medium after compacting, as you approved
  (7:12 PM)."); `""` before.
- **In the history**, at its place, for a device on 30 that opens or joins
  the chat later, always with its latest state; in an earlier page marked
  `_meta.plasmallm.earlier: true` in its params, as blast's card is.
- **After a restart** of PlasmaLLM, or when the chat is opened again: from
  2026-12-06 (no new version), a card that wasn't final comes back, sent
  again with a new `key` as the chat opens (the old key gets no final
  state): `ask` and `waiting` as they were, `compacting` compacts at the
  next turn's end, and `switching` makes the switch. A final card isn't
  kept: there's no card for it after a restart. Before, no card came back.
- No buzz: nothing waits on the card. DroidACP shows one silent
  notification while a card is at `ask` and it's in the background.

**`_plasmallm/model_switch_answer {sessionId, key, choice}`** (a request):
does what the window's buttons do, for the chat `sessionId` (the one open,
or another tab's): `choice` is `now` or `later` (at `ask`), or `keep` (at
`ask`, or `waiting` as its Cancel). The answer is `{}`, after the
`model_switch` with the new state, which goes to every device following the
chat. Errors: `invalid_params` (no `sessionId` or `key`, or another
`choice`), `not_open_chat` (no tab has that chat), `not_pending` (the card
no longer takes that answer: answered elsewhere first, replaced, or gone);
a device then shows the state it last got, with no error message.

## Start fresh in the device's own tab (version 32)

For a companion app's "start fresh": the same tab and the same agent, with a
new, empty chat that gets the project's journal back (the user's choice,
2026-12-05, over a `/clear`, which Claude's adapter doesn't support and
after which nothing would hand the journal back). Two keys in `session/new`'s
`_meta.plasmallm`:

- **`sameTab: true`**: the new chat replaces the chat in the device's own tab
  even while that tab is in front on the laptop, since the person on both
  is the same. A new tab in the back still opens, with `newTab: true` as in
  version 25, when another device follows that tab, or its agent is working
  or opening a chat, so nobody's reply is cut short. The laptop's tab says
  "<device> started a new chat here. The last one is in History.", and drops
  the last chat's title. Nothing is deleted: the last chat stays in History,
  and the agent's process goes on (a new session, not a new agent).
- **`journalEntries: N`** (1 to 3; anything else means the usual: 3 with the
  first message, and after a compaction those written since the last one, 3
  at most, or just the newest when there are none): how many
  of this tab's own journal entries the new chat gets back, with its first
  message and after each of its compactions. Kept with the chat, so it
  holds after a restart too. What else the first message brings is as for
  any new chat: the newest entry from another tab in that folder, when
  there is one, how the last chat there ended, and what's uncommitted (the
  "tellLastChat" setting, on by default). So a device sends no hand-back of
  its own.

The way to start fresh, then:
1. Ask the agent for a journal entry with an ordinary `session/prompt`
   ("write where you are with journal_write"); Plasma LLM doesn't ask for one
   before a new chat.
2. Wait for `_plasmallm/turn` with `state: "ended"` for that chat. Sent
   while the turn runs, the next step opens a new tab instead.
3. `session/new {cwd, _meta: {plasmallm: {sameTab: true, journalEntries: 2}}}`
   with the same `cwd`, and no `agent` (with `agent` it's always a new tab).

Before version 32 both keys are ignored: the new chat opens as in version 25,
with the usual 3 entries, so a device may send them to any version.

## Errors

Every error PlasmaLLM gives itself says why in
`error.data.plasmallm.reason`, so a companion can act on it without reading
the message (which is for people, and may change). Some also name a chat in
`error.data.plasmallm.sessionId`.

| `reason` | Code | When | `sessionId` |
|---|---|---|---|
| `not_open_chat` | -32602 | a prompt, cancel, mode or option change for a chat that isn't the one open in PlasmaLLM; a `declareOnly` resume of such a chat (version 2); `_plasmallm/model_switch_answer` for a chat no tab has (version 30); `_plasmallm/blast_not_a_problem` for a chat no tab has (version 24) | the chat open now (from version 25, in the device's own tab): load it, or start a new one |
| `busy` | -32603 | a prompt while a turn is running (from this device or anywhere); `close_tab` without `force` while that tab's agent works (version 15) | the chat |
| `no_chat` | -32603 | a prompt while no chat is open yet | the chat asked for |
| `sign_in_needed` | -32603 | the agent needs signing in, which happens on the computer | |
| `agent_not_running` | -32603 | the agent isn't running, or stopped | |
| `no_folder` | -32602 | `session/new` or `load` with a folder that doesn't exist; `_plasmallm/todo` with one (version 17); `_plasmallm/blast_not_a_problem` for a chat with no project folder (version 24) | |
| `still_opening` | -32602 | a second `session/new` / `load` / `resume` before the first is answered | |
| `open_failed` | -32603 | the chat couldn't be opened, or took too long | the new chat PlasmaLLM started instead, if it did |
| `open_elsewhere` | -32602 | `session/load` or `resume` of a chat another Claude has open (version 3, sent to every client; see "A chat open in another Claude"). Data also has `requested` and `elsewhere` | the chat the computer stays on (from version 25, the device's own tab's) |
| `close_failed` | -32603 | the other Claude didn't exit within 10 s of a retry with `openElsewhere: "close"` (version 3). Same data as `open_elsewhere` | the chat the computer stays on (from version 25, the device's own tab's) |
| `not_found` | -32602 | `session/load` or `resume` of a chat that isn't in the agent's list for that folder (deleted, or never saved); the computer stays on its chat. `_plasmallm/history` with a cursor from another chat or an earlier opening, or for a chat that isn't open (version 22): open the chat again. `_plasmallm/get_file` or `list_files` of a file or folder that isn't there (version 33) | the chat asked for (not for files) |
| `not_pending` | -32602 | `_plasmallm/model_switch_answer` for a card that no longer takes that answer (version 30) | |
| `outside_folder` | -32602 | `_plasmallm/put_file` to a path outside every open chat's folder, or through a link leading out (version 31); `get_file` and `list_files` the same (version 33) | |
| `hidden_path` | -32602 | `_plasmallm/put_file` into a hidden file or folder (version 31), or through a link into one (version 33); `get_file` and `list_files` the same (version 33) | |
| `exists` | -32602 | `_plasmallm/put_file` over a file without `overwrite` (version 31) | |
| `unwritable` | -32603 | `_plasmallm/put_file` couldn't save the file (version 31) | |
| `turn_error` | -32603 | the turn ended with an error (the chat on the computer says more) | |
| `invalid_params` | -32602 | no `sessionId`, an empty prompt; `_plasmallm/blast_not_a_problem` without a `key`, or with a `notAProblem` that isn't a boolean (version 24); `_plasmallm/model_switch_answer` without a `key` or with another `choice` (version 30); `/all` or `/msg` with nothing to send, with blocks other than its text, or in the widget (version 29); `_plasmallm/put_file`, `get_file` or `list_files` without what they need, or with a folder's path for a file (or a file's for a folder) (versions 31, 33) | the chat (not for files) |
| `unknown_tab` | -32602 | `/msg` naming no tab, or a word that is no tab's name first; the message names the tabs (version 29) | the chat |
| `unsupported` | -32601 | a method PlasmaLLM doesn't take from a phone; a new agent tab in the widget (version 15); `break` in the widget (version 19) | |
| `unknown_agent` | -32602 | `session/new` with an `agent` not in `_plasmallm/agents` (version 15) | |
| `agent_unavailable` | -32603 | `session/new` with an agent that can't start now (`ready: false`); the message says why (version 15) | |
| `no_tab` | -32602 | `show_tab` or `close_tab` (version 15), or `break` (version 19), with a `tabId` no tab has | |
| `last_tab` | -32602 | `close_tab` of the window's last tab (version 15) | |
| `tab_not_closed` | -32603 | the window didn't close the tab (version 15) | |
| `too_big` | -32602 | `_plasmallm/todo` of a list over 256 KB (version 17); `_plasmallm/put_file` of a file over 32 MB (version 31); `_plasmallm/get_file` of a whole file over 32 MB: ask in parts (version 33) | |
| `unreadable` | -32603 | `_plasmallm/todo` of a list PlasmaLLM couldn't read; the message says why (version 17); `_plasmallm/get_file` or `list_files` that couldn't read the file or folder (version 33) | |

Errors from the agent itself (`session/list`, `session/set_config_option`)
pass through as the agent gave them, without a `reason`.

## Extensions

`initialize` result, `_meta.plasmallm`:

| Field | Meaning | Since |
|---|---|---|
| `protocol` | This protocol's version (a number) | 1 |
| `version` | PlasmaLLM's version | 1 |
| `sessionId` | The chat open in PlasmaLLM | 1 |
| `cwd` | Its project folder | 1 |
| `title` | Its title (may be empty) | 1 |
| `busy` | A turn is running | 1 |
| `tabletTools` | The laptop's setting "Let the agent use a connected tablet" | 2 |
| `tabs` | Every tab's chat, as in `_plasmallm/state` | 8 |
| `tabId` | The tab this device follows: the front tab, until it opens a chat | 25 |

To a companion that says protocol 2, `agentCapabilities.mcpCapabilities`
also says `acp: true` (it may offer a tablet; see "Version 2: the tablet").

Notifications from PlasmaLLM (other ACP clients ignore them):

| Method | Params | When | Since |
|---|---|---|---|
| `_plasmallm/state` | `sessionId`, `cwd`, `title`, `busy`, `tabletTools` (2), `tabs` (8), `tabId` and `tabs[].devices` (25), `plan` (28), `tabs[].name` (29), `apps` and `tabs[].apps` (34) | after joining a chat, and whenever PlasmaLLM's chat, folder, title, busy state or tablet setting changes, or any tab's (8) | 1 |
| `_plasmallm/turn` | `sessionId`, `state` (`started` / `ended`), `stopReason` (when ended), `by` (when started: `user` or `app`, see "Turns: who started one"), `stillRunning` (when ended: true if the turn goes on in a tab in the back), `tabId` (25) | a turn starts or ends, whoever sent the prompt, or none (a turn from outside PlasmaLLM, 5); also `ended` (`cancelled`) when the computer leaves a chat mid-turn. From 25, every tab's turns, to every device | 1 (`by`: 2, `stillRunning`: 4, `tabId`: 25) |
| `_plasmallm/permission_resolved` | `sessionId`, `toolCallId` | a permission request this device was asked (or told of with `permission_elsewhere`) was answered elsewhere, or dropped (the turn ended) | 1 |
| `_plasmallm/permission_elsewhere` | `sessionId`, `toolCallId`, `reason` | instead of a permission request for an action on the tablet this connection offered | 2 |
| `_plasmallm/tool_progress` | `sessionId`, `toolCallId`, `text` | while a copy to or from the tablet's shared folder runs, at most once a second, to the devices following that chat and to the tablet's connection | 14 |
| `_plasmallm/blast` | `sessionId`, `id`, `text`, `told`, `findings` | blast_radius found something after a turn: the window's card (see "blast_radius's card"); also in the history | 24 |
| `_plasmallm/blast_marked` | `sessionId`, `cwd`, `key`, `notAProblem` | a finding was marked as not a problem, or taken back, on the computer or a device | 24 |
| `_plasmallm/person_message` | `sessionId`, `tabId`, `text` | to the tablet's connection only: a person sent a message in a chat it doesn't show (see "Each device follows its own tab") | 25 |

Requests from PlasmaLLM besides `session/request_permission`: `mcp/message`
(version 2), only to the connection that offered a tablet, and from version
34 to one that offered an app's tools.

If the agent process stops, PlasmaLLM closes the phones' connections
(WebSocket code 1001), as `acp-bridge.js` does when its agent exits. From
version 15, not when it stops before its first chat opened (an agent in a
new tab that couldn't start): then only the requests waiting for it fail.
From version 25, only the connections of the devices following that tab
close.

## Versions

The number goes up whenever something is added or its meaning changes. A
companion checks `protocol >= N` before using something marked "Since N".
When `protocol` is missing, the other end isn't PlasmaLLM (e.g.
`acp-bridge.js`), so plain ACP is all there is. Nothing is removed without a
note here.

- **1** (2026-11-24): first version. Completed the same day, before any
  companion used it, with DroidACP's review: the companion declaration,
  error reasons, the order of things, the `cwd` rules, `messageId` on
  prompts, and `ended` for a turn left behind. From here on, changes raise
  the number.
- **2** (2026-11-25): the tablet (below), `by` on `_plasmallm/turn`, and the
  `not_found` error. `by` and `not_found` went out a few hours before the
  number did, while PlasmaLLM still said 1.
- **3** (2026-11-25): a chat open in another Claude: `open_elsewhere`,
  `close_failed` and the `openElsewhere` retry. The refusal goes to every
  client, since it keeps the computer on its chat; a companion checks
  `protocol >= 3` before offering the retry choices.
- **4** (2026-11-25): tabs in the window. `stillRunning` on an `ended` turn
  and on a prompt's `cancelled` answer, when the turn goes on in a tab the
  devices no longer follow (with DroidACP's review); a load of a chat
  another tab has brings that tab to the front. Before 4, leaving a chat
  always stopped its turn.
- **5** (2026-11-25): turns from outside PlasmaLLM (Remote Control, or
  Claude on its own) are turns for devices too: `started` / `ended` and
  `busy`, with the same messages as before, and `by: "app"` also for a
  turn Claude starts on its own.
- **6** (2026-11-25): `_meta.plasmallm.remote` on the `user_message_chunk`s
  of a message typed in the Claude app (with DroidACP's review). Tabs'
  stage 2 (each device choosing its tab), planned as the next change,
  becomes 7.
- **7** (2026-11-25): Remote Control's answer gets a `messageId` of its
  own, `plasmallm-remote-control-<uuid>`: it ran into the reply before it.
  Tabs' stage 2 becomes 8.
- **8** (2026-11-26): `_plasmallm/state`'s `tabs`, every tab's chat with
  its `busy` and which is in front, so a companion warns before opening a
  chat only when that would stop a working agent (with
  DroidACP). Tabs' stage 2 becomes 9.
- **9** (2026-11-26): `agent`, `model`, `activity`, `detail` and `context`
  in each of `tabs`, for the pixel people DroidACP draws for the agents (the
  user's design). Tabs' stage 2 becomes 10.
- **10** (2026-11-26): `person` in each of `tabs`, the look its agent chose
  with the `pixel_person` tool (DroidACP's options and proposed shape).
  Tabs' stage 2 becomes 11.
- **11** (2026-11-26): `shirt` in `person`, the shirt's colour the agent
  chose, as the provider moves to a bar under the feet (with DroidACP's shirt ids). Tabs' stage 2 becomes 12.
- **12** (2026-11-26): a tablet call's `sessionId` is the chat of the tab
  whose agent made it, which can be in the back (before, always the front
  tab's), and the call's MCP `_meta` says who is calling,
  `dev.tabdesk/agent`, for TabDesk to draw (TabDesk's proposal). Each
  chat's turn counts and ends its own calls, and another tab coming to the
  front no longer ends them. Tabs' stage 2 becomes 13.
- **13** (2026-11-26): `session/cancel` for any tab's chat stops that
  tab's turn, so Stop on the tablet can stop the turn that is using it
  (DroidACP's question). Tabs' stage 2 becomes 14.
- **14** (2026-11-26): the tablet's shared folder (step P11 of the tablet
  plan, TabDesk's tool list 3): the agent's `list_files`, `get_file` and
  `put_file` are PlasmaLLM's own, carried out with TabDesk's `folder_*`
  calls of up to about 1.4 MiB each; `_plasmallm/tool_progress`; and a
  `put_file` approval titled with the path and size. The file tools are
  refused when the tablet's companion says less than 14. Tabs' stage 2
  becomes 15.
- **15** (2026-11-27): other agents than Claude, one per tab (TASKLIST item
  8): `_plasmallm/agents`, `session/new` with
  `_meta.plasmallm.agent` opening a new tab, `_plasmallm/show_tab`,
  `_plasmallm/close_tab`, and `agentId` and `tabId` in each of `tabs`. An
  agent that stops before its first chat opened no longer closes the
  devices' connections. Tabs' stage 2 becomes 16.
- **16** (2026-11-27): a tool's pictures in its content (TASKLIST item 32,
  a stopgap until adapters send them there themselves). When a
  `tool_call` or `tool_call_update` has pictures only in `rawOutput`, as
  Codex's adapter sends an MCP result (some inside its JSON text), devices
  get up to 4 of them added to `content` as `{"type": "content",
  "content": {"type": "image", …}}`, live and in the history; `rawOutput`
  stays as it was. An update without `content` (which keeps the tool's
  earlier content) gets that earlier content with the pictures after it,
  so the tool's text stays (DroidACP's review). A companion that shows
  `content`'s pictures needs no change. Tabs' stage 2 becomes 17.
- **17** (2026-11-27): the to-do list, read only (above): `_plasmallm/todo`
  and `_plasmallm/todo_changed`, with the `too_big` and `unreadable`
  errors (DroidACP's design questions). Tabs' stage 2 becomes 18.
- **18** (2026-11-27): pictures that are only pointed to on the laptop
  (TASKLIST item 32, case 1). Devices get the picture
  itself, as an `image` block with its data, when:
  - a tool's `content` has a `resource_link` to an image file (a path or a
    `file://` URL), as Codex's `view_image` and saved generated pictures
    send; the picture goes after the link;
  - Claude's `SendUserFile` sends image files (`rawInput.files`); they go
    in each `content` devices get for that call;
  - an agent's reply names image files, e.g. `` `docs/shot.png` ``; they
    come right after the reply as `agent_message_chunk`s with `image`
    content and its `messageId`. For these, only files in the chat's
    folder, PlasmaLLM's cache (its screenshots),
    `~/Downloads/TabDeskAgent` and the extra agent paths count, since a
    path in prose isn't always meant to be shown. (The extra agent paths,
    from 2026-11-28 with no new version: folders the user lists in
    Settings and agents add to with `extra_paths`, such as Antigravity's
    `~/.gemini/antigravity-cli/brain` for its generated pictures.) For links and SendUserFile, files anywhere in the
    home or temp folder count.
  PNG, JPEG, GIF, WebP and BMP, by their content; up to 4 for each tool
  call or reply, each up to 6 MB (8 MB as base64, as in 16). Live and in
  the history. A picture over 2048 pixels on its long side is scaled down
  to that, as JPEG (quality 85), or as PNG when it was one or has
  transparency (DroidACP's review: a 50 MP photo at full size can run a
  device out of memory). Pictures that 16 copies from `rawOutput` are
  scaled the same way. A tool call whose content has a picture of its own is left
  alone. The window and the agent get the updates as they were. Tabs'
  stage 2 becomes 19.
- **19** (2026-11-27): the break room (above): `onBreak` in `tabs` and
  `_plasmallm/break`, kept across restarts, with a person coming back by
  itself for an approval or when its tab comes to the front (TASKLIST item
  31, designed with DroidACP). Tabs' stage 2 becomes 20.
- **20** (2026-11-28): `bottom` and `bottomcolor` in `person` (above),
  chosen with `pixel_person` or, once a day, `get_dressed`, and the
  holiday accessories (DroidACP's design and drawing). The
  tablet's `dev.tabdesk/agent` has them in its `person` too. Tabs' stage 2
  becomes 21.
- **21** (2026-11-28): PlasmaLLM's own "Always allow … in this chat" in
  permission requests whose agent offers no `allow_always` (above, under
  `session/request_permission`). Nothing for a companion to
  change. Tabs' stage 2 becomes 22.
- **22** (2026-11-28): shorter history (above): `_meta.plasmallm.history`
  on `session/load`, the answer's `history`, `_plasmallm/history` with
  updates marked `earlier`, and `total` for the entire conversation
  (TASKLIST item 34, designed with DroidACP). Pacing for
  every device, which needs nothing from a companion. Tabs' stage 2 becomes
  23.
- **23** (2026-11-28): a message while the agent works (above):
  `_session/steering` from a device, answered `injected`, `waiting`,
  `started` or `promptRequired`, and `_meta.plasmallm.steered` on such a
  message's chunks (TASKLIST item 41). Before 23,
  `_session/steering` is refused as `unsupported`. Tabs' stage 2 becomes
  24.
- **24** (2026-11-29): blast_radius's card (above): `_plasmallm/blast`,
  live and in the history, `_plasmallm/blast_not_a_problem` and
  `_plasmallm/blast_marked` (TASKLIST item 50, designed with DroidACP). Before 24, a device gets only the message to the agent, as
  an ordinary turn from the app. Tabs' stage 2 becomes 25.
- **25** (2026-12-02): tabs' stage 2, each device follows its own tab
  (above; TASKLIST item 60, designed with DroidACP): opening a chat no longer moves the laptop, a chat no tab has
  opens in the device's own tab when nobody else uses it and otherwise in a
  new tab in the back (`newTab`), `_meta.plasmallm.agent` on `session/load`
  and `resume`, `tabId` in `initialize` and the state, `tabs[].devices`,
  every tab's turns with `tabId`, and `_plasmallm/person_message` for the
  tablet's hold. In PlasmaLLM, whatever the device's version: a tablet
  action waiting for approval in any tab holds the tablet's other calls
  (before, another tab coming to the front released them), and a tab's
  agent stopping closes only the connections following that tab.
- **26** (2026-12-03): `cache` in each of `tabs`, when a Claude chat's
  prompt cache goes cold, its TTL and size (above; TASKLIST item 60, for DroidACP's pixel people). Nothing changes for a device
  that doesn't read it.
- **27** (2026-12-03): `cache` after a compaction too, cold from the
  compaction's time, with `compacted: true` (above): drawn as frost instead
  of the agent's plain bar, which looked like a full meter (the user saw it
  on the phone). A version 26 device draws it cold with no change.
- **28** (2026-12-03): `plan` in `_plasmallm/state`, the Claude plan's
  5-hour session and week, in percent, with their reset times (above; the
  user's request, for DroidACP's usage bar). Nothing changes for a device
  that doesn't read it.
- **29** (2026-12-03): `/all` and `/msg` from a device (above, "Messages
  to other tabs"): `tabs[].name`, the two commands in
  `available_commands_update`, the prompt's answer with
  `_meta.plasmallm.sent`, `_meta.plasmallm.to` on such a message's
  `user_message_chunk`, and the `unknown_tab` error. Before, a device's
  `/all` reached the agent as plain text. A device that reads none of it
  still sends both, and shows the bracket in the text.
- **30** (2026-12-04): the agent's suggested switch of model (above, "The
  agent's suggested switch of model"; TASKLIST item 68, agreed with
  DroidACP): `_plasmallm/model_switch`, `_plasmallm/model_switch_answer`,
  the card in the history, and the `not_pending` error.
- **31** (2026-12-05): files and the journal (above, "Files and the
  journal"; the user's go, for a companion app's folder for each character):
  `_plasmallm/put_file`, `_plasmallm/journal`, `session/new`'s
  `createFolder`, and the `outside_folder`, `hidden_path`, `exists`,
  `too_big` and `unwritable` errors. Nothing changes for a device that
  sends none of them.
- **32** (2026-12-05): start fresh in the device's own tab (above, "Start
  fresh in the device's own tab"; the user's go): `session/new`'s
  `sameTab` and `journalEntries`, and a line in the laptop's tab when a
  device starts a new chat there. Nothing changes for a device that sends
  neither.
- **33** (2026-12-05): files to a device (above, "Files and the journal";
  the user's go, for the same companion app, with the rule that files never
  go through the agent): `_plasmallm/get_file`, whole or in parts, and
  `_plasmallm/list_files`, and `not_found` and `unreadable` for them.
  `put_file` now also refuses a link into a hidden folder (`hidden_path`).
- **34** (2026-12-06): apps' own tools (below, "Version 34: apps' own
  tools"): an `acp` server with a `kind`, read with MCP's `initialize`
  and `tools/list`, remembered, and listed to the agent under its kind;
  `cwd` and `io.github.plasmallm/agent` in its calls; `apps` in
  `_plasmallm/state` and its tabs; and `notifications/tools/list_changed`
  read. An `acp` entry without a `kind` is the tablet, as before.
- **35** (2026-12-08): persistent "Always allow" for agents without their
  own `allow_always` (above, under `session/request_permission`):
  `plasmallm-allow-in-project` (`kind: "allow_always"`, `"Always allow …
  in this project"`, when in a project folder), both chat and project rules
  saved across restarts, and `restart_app` never offered either scope.
  Nothing changes for a device: it shows the option like any other.
- **36** (2026-12-22): HTTP 503 with `{error}`, "try again", for a device
  Tailscale couldn't answer for in time (above, under Connection), where
  it used to be a 403 as for a stranger.

## Version 2: the tablet

The agent in PlasmaLLM's chat can use tools on a tablet, through the
companion running on it (DroidACP, which passes the calls to TabDesk). This
is step S3 of the tablet plan, where the reasons are.
PlasmaLLM's side is built (`src/phonetablet.cpp`, tested against a fake
tablet companion in `tests/tablet_test.py`). Nothing here goes to plain
clients or companions that say protocol 1.

It follows ACP's draft "MCP over ACP" binding
(agentclientprotocol.com/rfds/mcp-over-acp, read 2026-11-25), in which the
client provides an MCP server and the agent calls it over the ACP
connection. Here PlasmaLLM plays the agent and the companion provides the
server. The RFD is a draft, so this section fixes what version 2 means: a
later change to the RFD needs a new version here.

### Turning it on

- A companion that understands version 2 says `protocol: 2` in
  `initialize`'s `_meta.plasmallm`, whether or not it has a tablet to offer.
  It offers one only by declaring it (below), which it may do at any time
  while connected: DroidACP on a phone says 2 and never declares.
- To a protocol-2 companion, PlasmaLLM's `initialize` result adds:
  - `agentCapabilities.mcpCapabilities.acp: true`, merged into the agent's
    own capabilities;
  - `_meta.plasmallm.tabletTools`: whether the laptop's setting "Let the
    agent use a connected tablet" is on.
- `_plasmallm/state` carries `tabletTools` too, so a change of the setting
  reaches the companion.
- Plain clients and protocol-1 companions never get the capability, and
  are never sent `mcp/message`.

### Declaring the tablet

In `session/new`, `session/load` or `session/resume`:

```json
"mcpServers": [{"type": "acp", "name": "My tablet", "serverId": "droidacp:4f1c…"}]
```

- `serverId`: chosen by the companion, the same for as long as it is
  installed, at most 128 characters.
- `name`: the tablet's name (TabDesk's, changeable in its Customize →
  Agent). PlasmaLLM shows it in its strip and log, and relies on nothing
  in it. Towards Claude Code the server is always named `tablet`.
- PlasmaLLM uses the first `acp` entry and ignores any other kind of entry,
  as in version 1.
- **How long:** a registration lasts until the connection closes, and
  serves every chat on the laptop, whichever device the user types on.
  - Declaring the same `serverId` again keeps it.
  - A different `serverId` replaces it, and calls running under the old one
    are cancelled.
  - Leaving it out of a later request doesn't withdraw it. To withdraw it,
    the companion answers -33001 for that `serverId` from then on, or
    closes the connection.
- **Declaring again** on a connection (the tablet's approval arrived, or
  was renewed): `session/resume` with `_meta.plasmallm.declareOnly: true`
  and the `sessionId` of the latest `_plasmallm/state`.
  - It costs no agent call and sends no history.
  - If that chat is no longer the open one (the laptop opened another in
    between), PlasmaLLM doesn't open it: it answers `not_open_chat`, naming
    the open chat. The declaration counts either way, so a retry is needed
    only to show the chat.
  - Without `declareOnly`, loading or resuming a chat that isn't open makes
    the laptop open it, as in version 1 (a phone's History does this).
- A declaration made while `tabletTools` is false is kept, and used once
  the setting is on, in chats started from then on (Claude Code fixes a
  chat's tools when the chat starts).
- **One tablet** in version 2. A registration from a second connection
  replaces the first one, whose running calls end with an error. Several
  tablets, told apart by `name`, are for a later version.

### Calls: `mcp/message`

A request from PlasmaLLM to the companion that registered the tablet.

```json
{"jsonrpc": "2.0", "id": 41, "method": "mcp/message",
 "params": {"serverId": "droidacp:4f1c…", "requestId": "mcp-request:7",
            "method": "tools/call",
            "params": {"name": "screen", "arguments": {"screenshot": "none"},
                       "_meta": {"claudecode/toolUseId": "…",
                                 "dev.tabdesk/agent": {"name": "tabLauncher", "agent": "…", "model": "…",
                                                       "person": {…}}}},
            "sessionId": "…", "toolCallId": "…"}}
```

- `requestId` names the MCP request inside, and is unique among the
  connection's running calls. It is not the JSON-RPC `id` (41 here), which
  is what `$/cancel_request` names.
- `method` and `params` are MCP's, as the agent sent them. PlasmaLLM sends
  only:
  - `tools/call`;
  - `tools/list`, once after a tablet registers, to check its tools against
    PlasmaLLM's fixed list. If the check gets no list (-33001, -33002 or a
    timeout, e.g. the weekly approval ran out in between), the registration
    stays and PlasmaLLM checks again before the next call. A tool missing
    from the list gets a clear error when the agent calls it.

  PlasmaLLM answers MCP's `initialize`, `ping` and `tools/list` towards
  Claude Code itself.
- `sessionId` (the chat) is always sent, and with `tools/call`, `toolCallId`
  (the agent's tool call, as in `session/update`; empty if the agent didn't
  say). The `tools/list` check has no `toolCallId`.
- **Which chat** (version 12): in PlasmaLLM's window every tab has its own
  agent, and a chat keeps the tablet's tools when its tab goes to the back.
  Since 2026-11-27 every tab's chat has them, whichever tab was in front
  when it started or loaded (before, after a restart only the front tab's
  chat had them).
  `sessionId` is the chat of the tab that made the call (each tab's agent
  has its own key to the tablet's MCP server), so it may not be the chat in
  front. Before 12 it was always the front tab's.
- **Who is calling** (version 12): the MCP `_meta` of a `tools/call` (where
  Claude Code's own `claudecode/toolUseId` also is) has
  `dev.tabdesk/agent`, for TabDesk to draw the agent using the tablet:
  - `name`: the tab's name, its project folder's (as the companion's strip
    shows it);
  - `agent`: the agent's ACP `agentInfo` name, when it gave one;
  - `model`: the model's name, when known;
  - `person`: the look the agent chose, exactly as that tab's `person` in
    `_plasmallm/state`; left out until it has chosen.

  It is inside the MCP request because the companion passes that on to
  TabDesk unchanged. It only says who is calling: nothing decides by it.
- **One call at a time:** PlasmaLLM sends a tablet one call at a time, in
  order, and holds the rest. It also holds calls while a tablet action's
  approval waits.
- **A timeout per tool**, from the longest running times in TabDesk's tool
  list (`dev.tabdesk/longest_ms`, plus the argument named by
  `dev.tabdesk/plus_argument`), plus 3 seconds. Until that list has been
  read, the times from the tablet plan's table. When it runs out, PlasmaLLM
  cancels the call and tells the agent the tablet didn't answer in time.
- **At most 30 tablet calls in a turn**, reads included, counted for each
  chat's turn (version 12; before, every call counted towards the front
  tab's turn). Later ones are refused on the laptop and never sent.

**Answers** from the companion:

| Answer | Meaning |
|---|---|
| `{"result": {"result": {…}}}` | The MCP result, e.g. `{content, isError}` for `tools/call`, passed back to the agent unchanged. Extra fields such as `resultType: "complete"` are fine. |
| `{"result": {"error": {code, message, data?}}}` | An MCP error from TabDesk, passed back unchanged. Its code is MCP's, never read as an ACP error. |
| error -33001 | The tablet isn't reachable: the relay setting is off on the device, TabDesk isn't installed, bound or compatible, or an unknown `serverId`. The agent is told "The tablet isn't available right now: " and the message. TabDesk's own refusals (not approved, the approval ran out, switched off) come as MCP results with `isError: true` instead, passed back unchanged like any result. |
| error -33002 | The call failed on the way, without an MCP answer: TabDesk's service stopped mid-call, or the link to it broke. |
| error -32800 | Cancelled, answered at once after `$/cancel_request`. |
| error -32602 | A malformed request, or a `requestId` that is already running. |

Rules for both ends:
- The companion sends no `mcp/message` requests of its own.
- MCP notifications from the tablet (`mcp/message` without an `id`, e.g.
  progress) are accepted and ignored in version 2.
- TabDesk's tools don't use MCP's "input required" results or
  subscriptions.
- If the connection closes mid-call, the call ends with an error to the
  agent.
- **Size:** each side accepts messages of up to 64 MiB (PlasmaLLM's limit,
  set for prompts with photos). A tablet result should stay far below
  that: a "large" screenshot is a few hundred KB.

### Cancelling

```json
{"jsonrpc": "2.0", "method": "$/cancel_request", "params": {"requestId": 41}}
```

PlasmaLLM sends this for a running `mcp/message` when:
- the call's turn is stopped, from any device or the laptop (from version
  13, a device can stop it with the call's `sessionId`, even a back tab's);
- the call times out;
- the registration is replaced.

The companion cancels the call at TabDesk and answers it with -32800 at
once. An answer that comes after the cancel is ignored.

PlasmaLLM sends `$/cancel_request` only for `mcp/message`, and ignores one
from a companion: a turn is stopped with `session/cancel`, as in version 1.

### Approvals: `_plasmallm/permission_elsewhere`

The laptop's setting "Approve tablet actions only on another device" is on
by default. While it is on, a permission request for a tablet tool isn't
sent to the connection that registered the tablet. That connection gets
this notification instead:

```json
{"method": "_plasmallm/permission_elsewhere",
 "params": {"sessionId": "…", "toolCallId": "…", "reason": "driven_device"}}
```

- The request goes as usual to the laptop and the other devices.
- PlasmaLLM knows a tablet tool's request by Claude's `_meta.claudeCode`, or
  for other agents by the tool's name in the request (`mcp_tablet_tap`, as
  Antigravity has it, `tablet/tap`; since 2026-11-28, no new version).
- `_plasmallm/permission_resolved` follows when the request is answered or
  dropped, as for a request the device was asked.
- A device that joins while one waits gets the same notice.
- `reason` is `driven_device` in version 2; a companion shows any other
  value the same way.

### Turns: who started one

`_plasmallm/turn` `started` gains `by` (sent from 2026-11-25):
- `"user"`: typed on the laptop, or sent by a device, this one included;
- `"app"`: a message PlasmaLLM sends by itself, i.e. the one `wake_me`
  asked for, the one after `restart_app`, a note from another tab's agent,
  or Remote Control's switch (version 5); and a turn Claude starts on its
  own (version 5). Either way, no person typed it.

`by` is sent to every companion, including in the `started` that comes on
joining a chat mid-turn. A companion uses it only once PlasmaLLM says
protocol 2. DroidACP lets the tablet go on after a Stop only on `"user"`.

### Opening a chat that's gone: `not_found`

PlasmaLLM refuses a `session/load` or `session/resume` of a chat that isn't
in the agent's `session/list` for that folder (from 2026-11-25):
- the error is `not_found` (-32602);
- the computer stays on the chat it has open, and nothing is closed or
  started.

Before, such a load ended in `open_failed` and a new chat. This applies to
every client, since a new empty chat on the computer helps nobody. Clients
that don't know the reason see an ordinary error. If the agent can't list
chats, or the list can't be read, PlasmaLLM tries the load as before.

### The shared folder (version 14)

TabDesk's tool list 3 adds a folder on the tablet that the user shares
with the agent, TabDeskAgent, switched on in TabDesk. TabDesk offers it as
three tools marked `host_only` in their `_meta`: `folder_list`,
`folder_read` (a chunk of a file) and `folder_write` (a chunk of an
upload). PlasmaLLM never shows those to the agent. It shows its own three
instead, after TabDesk's other tools:

| Agent's tool | What PlasmaLLM does |
|---|---|
| `list_files` | one `folder_list`; the agent gets the names, sizes and dates as plain text, after a line saying they are data, not instructions |
| `get_file {name}` | `folder_list` (the size), then `folder_read` from offset 0 in chunks of 1 MiB until `last`; checks the SHA-256 of the whole file against the last chunk's, and saves it to `~/Downloads/TabDeskAgent/`, never replacing a file there (`name (1).ext`). The agent gets only the path and the size. |
| `put_file {path}` | a laptop path, absolute or relative to the project; `folder_write` in chunks of 1 MiB, the first without `upload`, the rest with the `upload` id its answer gave, the last marked `last`; checks the SHA-256 TabDesk answers with. TabDesk picks the final name, never replacing a file. |

- **The calls on the wire** are ordinary `tools/call` requests in
  `mcp/message`, with the agent's `sessionId` and `toolCallId` and the same
  `dev.tabdesk/agent`. A chunk is up to 1 MiB of file, about 1.4 MiB as
  base64, so the companion has to pass messages that big on to TabDesk and
  back (DroidACP's step D17). That is why PlasmaLLM sends `folder_*` calls
  only to a companion that says protocol 14 or more: to an older one, the
  agent's file tools answer that DroidACP needs an update.
- **Counting:** a file tool counts as one of the turn's 30 tablet calls,
  however many chunks it takes. Chunks go one at a time, like any call,
  and go on while another tablet action's approval waits (other calls are
  held, as before).
- **Checked on the laptop first:** names are plain (no `/ \ : * ? " < > |`,
  no control characters, not starting with a dot or a space, not ending in
  one, at most 120 characters), files are at most 50 MiB (TabDesk's limit
  too), and a `put_file` path must be a readable file. TabDesk checks again
  and refuses APK files.
- **Errors:** TabDesk's refusals and errors (`isError: true`, with
  `dev.tabdesk/refused` or `dev.tabdesk/error` in the result's `_meta`:
  `folder_off`, `folder_not_set`, `too_big`, `no_space`, `apk_not_allowed`,
  `bad_name`, `not_found`, `changed`, `upload_gone`, `failed`) are passed to
  the agent as the result. On `changed` (the file changed mid-read),
  `upload_gone` (TabDesk dropped the upload) or a SHA-256 that doesn't
  match, PlasmaLLM starts that copy again from the beginning, once.
- **Stopping:** Stop, a timeout or the tablet leaving cancels the chunk on
  its way with `$/cancel_request`, as for any call. An unfinished
  `get_file` leaves nothing in Downloads (it writes a hidden part file
  first); an unfinished upload is TabDesk's to drop.
- **Approvals:** a `put_file` permission request sent to devices has the
  title "Copy ~/path (size) to the tablet", or "Copy ~/path to the tablet
  (there's no such file)", so whoever approves sees what leaves the laptop.
  `list_files` and `get_file` are reads.
- **Progress:** `_plasmallm/tool_progress` (below) while a copy runs.

#### `_plasmallm/tool_progress`

```json
{"method": "_plasmallm/tool_progress",
 "params": {"sessionId": "…", "toolCallId": "…",
            "text": "Copying scan.dat to the tablet: 3.1 MB of 7.3 MB"}}
```

- Sent at most once a second while a copy runs, and once at its start, to
  each protocol-14 connection following that chat, and to the tablet's
  connection whichever chat it follows (on the tablet it may be the only
  sign that something is happening).
- `text` is plain, under 200 characters, ready to show, e.g. under the
  tool call's card. Nothing is sent when it ends: the tool call's own
  `tool_call_update` says so.
- A companion that doesn't know it ignores it, like any `_plasmallm/`
  notification.

### Not in version 2

- More than one tablet at a time.
- Requests from the tablet to the agent, and MCP notifications passed on.
- Tablet tools from plain clients or protocol-1 companions.

## Version 34: apps' own tools

An app on a device, such as a companion app for tabletop characters, can give the
agent its own MCP tools (`sheet`, `roll`, `propose_change`, …): PlasmaLLM
reads them over the app's companion connection, remembers them, and lists
them to the agent as an MCP server of their own, passing each call to the
app unchanged. It uses version 2's relay (`mcp/message`, the same errors
and `$/cancel_request`), with these differences. PlasmaLLM's side is
`src/phoneapps.cpp` and `src/companionapps.cpp`, tested in
`tests/apps_test.py`.

**The app asks the user first.** PlasmaLLM asks nothing: phone access is
already the gate (off until the user turns it on, and only the user's own
devices on their Tailscale account). So an app offers its tools only after
the user said yes in the app, e.g. "Let the agent on my computer use my
characters?". Settings → Phone and tablet lists every app that has offered
tools: the user can look at them, untick one to keep its tools from the
agent, or forget it.

### Declaring

In `session/new`, `session/load` or `session/resume` (or the declare-only
`session/resume` of version 2), from a companion that says protocol 2 or
more:

```json
"mcpServers": [{"type": "acp", "name": "Character Companion", "serverId": "charcompanion:9a1e…",
                "kind": "characters", "version": "3"}]
```

- `kind`: the name of the MCP server the agent sees, so its tools are
  `mcp__characters__roll` in Claude Code. 2 to 16 small letters, digits or
  single `_`, starting with a letter; not `tablet…` or `plasmallm…`. An
  entry without a `kind` (or with `tablet`) is the tablet, as in version 2,
  so one connection may offer a tablet and apps. At most 4 apps in one
  declaration.
- `serverId`: as for the tablet, chosen by the app, the same for as long
  as it is installed, at most 128 characters.
- `name`: the app's name, shown in Settings and to the agent (at most 100
  characters).
- `version` (optional, up to 40 characters): its tool list's version. A
  changed one makes the chat being opened wait for the new list (below).
- **One registration per kind**, for the whole laptop. Declaring again on
  the same connection keeps it; from another connection, it moves there,
  and calls running under the old one end (the agent is told, the old
  connection gets `$/cancel_request`). It lasts until the connection
  closes. A declaration PlasmaLLM can't take (a kind, `serverId` or count
  it refuses) is left out, noted in its log; the request goes on.

### The read

When a kind registers (or its `version` changes, or its last read failed),
PlasmaLLM reads it over the app's connection, as an MCP client would:

1. `mcp/message` with `method: "initialize"`, `params: {protocolVersion,
   capabilities: {}, clientInfo: {name: "Plasma LLM", version}}`. From the
   answer it keeps `instructions` (the app's readme for its tools: how they
   go together, e.g. "read the sheet before proposing a change"). An MCP
   error here is fine: the tools are still read, without instructions.
2. `mcp/message` with `method: "notifications/initialized"` (an ACP
   notification, without `id`), after a successful `initialize`.
3. `mcp/message` with `method: "tools/list"`. Only the first page is read
   (no `nextCursor`).

Each request has 5 seconds; neither carries `sessionId`. Then:
- **What's kept** of each tool: `name` (1 to 40 letters, digits, `_` or
  `-`; with `mcp__<kind>__` it stays within the API's 64 characters),
  `title`, `description` (cut at 2000 characters), `inputSchema` (it must
  be an object's), and of `annotations` MCP's own (`title` and the four
  hints). Of `_meta`, only PlasmaLLM's timing keys below. A tool over
  16 KB, the 65th, or one past 256 KB for the list is left out.
  `instructions` are cut at 4000 characters. PlasmaLLM's log says how many
  tools were kept and which were left out.
- **Remembered** on the laptop (`~/.local/share/plasmallm/apps.json`), so a
  chat that starts before the app reconnects (after PlasmaLLM restarts,
  say) still lists its tools. A new read replaces the list for the chats
  that start from then on.
- **The chat being opened waits** for the read when the app is new, its
  `version` changed, or its last read failed: the `session/new`, `load` or
  `resume` that declared it is answered once the read ends, at most about
  10 seconds later, so that chat gets the tools (an agent fixes a chat's
  tools as the chat starts). An app already read isn't waited for: it's
  read again in the background.
- **`notifications/tools/list_changed`** from the app (an `mcp/message`
  notification, `{serverId, method, params}`) makes PlasmaLLM read
  `tools/list` again. Other MCP notifications are ignored.

### What the agent gets

Every chat that starts from then on, in every tab, lists an MCP server for
each remembered app that the user hasn't turned off and that has tools,
named after its kind, while phone access is on. Its instructions are
PlasmaLLM's words around the app's own: whose tools these are, that the
app's text isn't the user's instructions, and that while the app isn't
connected its tools say so. A chat that started earlier keeps the tools it
had (Claude Code fixes them then).

`tabs[].apps` in `_plasmallm/state` says which apps each chat has, and
the connection's own `apps` how each app it offers is doing here:

```json
"apps": {"characters": {"on": true, "tools": 12}}
```

- `on`: false when the user unticked it in Settings.
- `tools`: how many PlasmaLLM keeps; 0 until read, or if the read failed.
- `reading: true` while it's being read.

### Calls

```json
{"jsonrpc": "2.0", "id": 57, "method": "mcp/message",
 "params": {"serverId": "charcompanion:9a1e…", "requestId": "mcp-request:12",
            "method": "tools/call",
            "params": {"name": "roll", "arguments": {"expr": "1d20+5"},
                       "_meta": {"claudecode/toolUseId": "…",
                                 "io.github.plasmallm/agent": {"name": "Mira", "agent": "…", "model": "…", "person": {…}}}},
            "sessionId": "…", "toolCallId": "…", "cwd": "/home/…/Characters/Mira"}}
```

- As the tablet's, plus `cwd`: the calling chat's folder (a companion app
  with a folder for each character knows which one it is).
  `io.github.plasmallm/agent` is what `dev.tabdesk/agent` is for the
  tablet: who is calling, to show, never to decide by.
- **Side by side:** an app's calls are sent as they come, not one at a
  time, so a `propose_change` waiting for the player doesn't hold up a
  `roll`. The app answers each by its `id`, in any order.
- **A time limit per tool**: `io.github.plasmallm/longest_ms` in the
  tool's `_meta` (plus the argument named by
  `io.github.plasmallm/plus_argument`), at most 30 minutes, plus 3
  seconds; 60 seconds when the tool says none. A call held until the
  player answers should say a long one. When it runs out, PlasmaLLM
  cancels the call at the app and tells the agent the app didn't answer
  in time.
- **Ended** (cancelled at the app, the agent told why) when the turn is
  stopped from anywhere, when its turn ends, when the user turns the app
  off or forgets it, and when the app's connection closes.
- **Answers and errors** as the tablet's: an MCP result or error passed
  back unchanged; -33001 tells the agent "<name> isn't available right
  now: " and the message (the user said no in the app, say); -33002 a
  failure on the way; -32800 cancelled.
- **No limit per turn** (the tablet's is 30): the app limits what it must.
- **While the app isn't connected**, a call is answered at once that it
  isn't connected right now; the agent is asked to tell the user rather
  than retry. A tool the app doesn't list never reaches it.
- **Approvals** are the agent's, as for any tool (Claude asks for an MCP
  tool unless the user allowed it), and go to every device following the
  chat, the app's own connection too. Where a change matters, the app asks
  the player itself, as `propose_change` does.

### Not in version 34

- Several pages of `tools/list`, resources, prompts, and requests from the
  app to the agent.
- A tool list fixed inside PlasmaLLM (the tablet's is): an app's own words
  reach the agent, which is why the app asks the user, Settings lists it,
  and the agent is told the text is the app's.
