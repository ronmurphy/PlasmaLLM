# Each device follows its own tab (draft)

TASKLIST item 60, a request (2026-12-02): "in DroidACP, tapping a
agent changes to that agents chat, but does not do so in PlasmaLLM … it would
let me be able to watch two chats, one on laptop, one on phone, at the same
time." Not built yet. DroidACP reviewed it against the
phone's code (2026-12-02) and its corrections are merged here. It would be
**version 25** of [companion-protocol.md](companion-protocol.md) (now 24,
`src/phonehost.cpp:48`): the "tabs' stage 2" planned since version 6.

## Today

- Devices follow the front tab: `PhoneHost` listens only to `m_session`, the
  front tab (`Preview.qml:97`, `:301`; `phonehost.cpp:228-256`), so a back
  tab's updates, turns and approvals reach no device.
- Loading a chat another tab has brings that tab to the front
  (`phonehost.cpp:1032` `chatWanted`, `Preview.qml:313-318`); a laptop tab
  switch moves every device, with `stillRunning` (`phonehost.cpp:207-266`,
  `:1754`); a chat no tab has replaces the front tab's (`:1165-1180`).

## The idea

A device on version 25 follows **a tab**: the one whose chat it last opened.
It moves only when it asks to, or when its own tab changes under it (the
laptop opens another chat there, or closes the tab). Only three things move
the laptop's front tab: the laptop itself, an older device, or
`_plasmallm/show_tab`.

## 1. Where a chat no tab has opens

**Rule:** the chat replaces the one in the device's own tab only when nobody
else is using that tab: it isn't in front on the laptop, no other device
follows it, and its agent isn't working. Otherwise the chat opens in a **new
tab at the end, in the back**, and the device follows that tab.
`session/new` follows the same rule. `session/new` with
`_meta.plasmallm.agent` (version 15) always opens a new tab, now in the back.

- **Nothing stops and the laptop doesn't change**, so version 8's "this stops
  a working agent" warning isn't needed on 25.
- **Agent and folder:** the device's tab's agent (a chat belongs to its agent,
  and `session/list` lists its chats); the `cwd` asked for (empty: the
  device's tab's), added to the recent folders. The window's saved folder
  stays.
- **Another agent's chat** (DroidACP's point): `session/load` and
  `session/resume` take `_meta.plasmallm.agent`, as `session/new` has since
  version 15; the phone sends it from the bookmark or chat list it opened
  from. When it differs from the device's tab's agent, the chat opens in a
  new tab in the back with that agent (`newTab: true`), since loading a
  Claude chat in a Codex tab fails. Today DroidACP brings a tab with that
  agent to the front first (`agentNeededFor`), which 25 has no need for.
- **Tab limits:** none today, on the laptop or from devices, but each tab runs
  its own agent process (about 125 MB for Claude). Reusing the device's own
  tab keeps a phone browsing History from piling up tabs (open question 2).
- **Like any tab:** saved, back after a restart; its person joins every
  people strip at the end, with the break room as before. A device starting
  to follow a tab brings its person back from the room, as opening its chat
  does today.
- **The answer** has `_meta.plasmallm.tabId` (15) and, new, `newTab: true`
  when a tab was opened for it ("opened in a new tab on the computer").

## 2. What `_plasmallm/state` says

Today the state's own `sessionId` and the tab marked `front: true` are the
same tab. On version 25 each device gets its own state:

- **`sessionId`, `cwd`, `title`, `busy`:** the device's own tab's chat, still
  "the chat this screen shows", so DroidACP's `followHost` works unchanged.
  New **`tabId`**: that tab. **`tabs[].front`** stays the laptop's front tab.
- **`tabs[].devices`** (new): how many devices follow that tab, this one
  included (older devices count on the front tab). With `front` and `busy` it
  tells a device beforehand whether rule 1 replaces its chat or opens a tab.

```json
{"sessionId": "b-chat", "cwd": "/home/me/beta", "title": "Fix the build", "busy": false,
 "tabletTools": true, "tabId": "5d0e77a1",
 "tabs": [{"tabId": "3f9a2c1e", "sessionId": "a-chat", "front": true,  "busy": true,  "devices": 0, …},
          {"tabId": "5d0e77a1", "sessionId": "b-chat", "front": false, "busy": false, "devices": 1, …}]}
```

A state goes out when any of these change, also when a device starts or stops
following a tab. A device follows the front tab (which `initialize` names)
until its first `session/load`, `resume` or `new`.

## 3. Approvals, the 🛑 hold and the tablet

| A request from… | the device's own tab | another tab |
|---|---|---|
| a phone on 25 | `session/request_permission`, as today | nothing; `tabs[].activity: "permission"` shows it, and following that tab brings the request |
| the tablet's connection on 25 | `permission_elsewhere` for a tablet action (setting on); other requests as usual | `permission_elsewhere` for a tablet action (setting on), so the person at the tablet knows one waits; nothing else |
| the laptop | the tab's card, its dot in the tab bar, a notification if the window isn't active | the same |
| a device before 25 | as today (front tab only) | nothing, as today |

- **Answers** go back to the tab that asked. Permission keys are counted per
  tab ("1", "2", …, `src/agentsession.cpp:3599`), so PlasmaLLM keeps them per
  tab.
- **The hold:** DroidACP on the tablet holds it when it sees a person's
  message starting with 🛑 (or "stop the tablet" and the like) in the chat it
  shows (DroidACP `AgentController.kt:1729-1738`). Today every screen shows
  the front chat; with own tabs it would miss a 🛑 typed in another tab. So
  the tablet's connection gets a new **`_plasmallm/person_message`**: the
  text of each message a person sends in a chat it doesn't follow (typed on
  the laptop, from another device, while the agent works, or from the Claude
  app), never PlasmaLLM's own (notes, wake_me, the tour, warnings), never a
  history replay, and never for the chat the tablet follows, where the
  `user_message_chunk` counts already, so one 🛑 isn't handled twice.
  DroidACP checks it as it checks a `user_message_chunk`, for the hold and
  "let the tablet go on". PlasmaLLM still doesn't read the phrases: DroidACP owns them
  (`TabletRelay.isHoldMessage`) and the hold, which covers every tab's agent.
- **The tablet tools** don't change: a call is its tab's (version 12) and goes
  to the tablet's connection whatever it follows; 30 calls per tab's turn;
  `session/cancel` stops any tab's turn (13); `tool_progress` already goes per
  chat and to the tablet (`src/phonefiles.cpp:520`). After a Stop the tablet
  goes on at a person's turn in any chat (`AgentController.kt:1878`), which
  it hears from every tab's turns (section 4).

## 4. Turns and updates

- **Each tab's chat streams to its devices:** `session/update`, mode and
  option changes, blast_radius cards, approvals. Devices on different tabs
  each get their own stream, paced per connection as in version 22.
  PlasmaLLM listens to every tab, not only the front one.
- **`_plasmallm/turn`** `started`/`ended` of **every** tab's chat goes to
  every device on 25, with a new `tabId` and, as now, the `sessionId` on
  every one (the phone matches turns by chat). A device shows only its own chat's
  (DroidACP already ignores others, apart from `userTurn()`); the rest serve
  notifications ("the agent in beta finished") and the tablet after a Stop.
- **`stillRunning`:** a laptop tab switch sends a device on 25 only a state.
  A device that loads another tab's chat during its own tab's turn gets
  today's answer (prompt `cancelled` and `ended`, both with `stillRunning`);
  the real `ended` comes later, as another tab's turn.
- **Its tab gets another chat** (on the laptop): as "the computer leaves a
  chat mid-turn" today. The turn stops, the device gets `ended`
  (`cancelled`), then a state naming the new chat, which it loads.
- **Its tab closes** (on the laptop, or another device's `close_tab`): the
  device moves to the front tab; a running turn ends `cancelled` (prompt and
  `ended`), without `stillRunning` since the agent stopped with its tab. The
  device can tell from the state: its old `tabId` is gone from `tabs`, so it
  can say "the tab you were on was closed on the computer". No new field
  (DroidACP offered an optional `left: "closed" | "replaced"`; not needed).

## 5. Compatibility

- **Negotiation as before:** the device names its version in `initialize`
  (`phonehost.cpp:839`), PlasmaLLM answers its own (`:818`); own tabs only
  when both are 25 or later. An older PlasmaLLM answers 24 or less, and
  DroidACP keeps today's ways (follow the front tab, warn before stopping).
- **A device on 24 or earlier, or a plain ACP client,** gets exactly today's
  behaviour: it follows the front tab, its loads bring tabs to the front, a
  chat no tab has replaces the front tab's, it gets `stillRunning` on
  switches, only the front chat's turns, and today's state fields only.
- **Mixed versions:** a device on 25 never moves the front tab or changes its
  chat, so older devices only see new tabs in `tabs`. An older device moving
  the front tab or replacing its chat reaches a device on 25 only if it
  follows that tab, as a chat change in its tab.
- **One gap:** an older DroidACP on the tablet with a phone on 25 misses a 🛑
  typed on the phone in a tab the tablet doesn't show (open question 6).
- **The Plasma widget** has one chat, its front tab: nothing changes.

## Other things that change or need deciding

- **Notifications:** the laptop's stay as today (`Preview.qml:682`, `:699`),
  so it also notifies for a phone's turn in a back tab while the window isn't
  active. DroidACP can notify for other tabs from `ended` with `tabId` and
  from `activity: "permission"`.
- **The window's tab status:** the dots and `unread` stay
  (`ProjectTab.qml:47-54`). Proposed: a phone mark on tabs a device follows,
  naming it in the tooltip.
- **wake_me and notes** are per tab already; their turns (`by: "app"`) now
  reach a back tab's devices. DroidACP still hides notes by their prefix.
- **Two devices on one tab:** as today. Each sees the other's prompts,
  approvals go to both (the first answer counts), the tab has `devices: 2`,
  and a chat no tab has, from either, opens a new tab, so neither pulls the
  chat from under the other.
- **A tab's agent stops:** today the front tab's agent stopping closes every
  connection (`phonehost.cpp:1703-1712`). With own tabs, only the connections
  following that tab close; a load into that tab starts its agent again.
- **To the device's tab, not the front tab:** `session/list`,
  `_plasmallm/history`, `_plasmallm/todo` without `cwd`, `set_mode`,
  `set_config_option`, `blast_not_a_problem`, the `not_found` check, and
  phone access's notes in the log. The agent's `devices` tool names it.
- **Restarts** give tabs new ids: a device that reconnects loads its chat by
  `sessionId` if a tab still has it, otherwise it follows the front tab.

## Proposed protocol (version 25)

Applies only when both ends say 25 or more; otherwise everything is as in 24.

| Message | Version 25 |
|---|---|
| `initialize` result, `_meta.plasmallm` | adds `tabId`: the front tab, which the device follows until it opens a chat |
| `session/load`, `session/resume` | its own tab's chat: joins. Another tab's chat: the device follows that tab, and the front tab stays. A chat no tab has: rule 1, or a new tab in the back when `_meta.plasmallm.agent` (new here) names another agent than the device's tab's. The answer's `_meta.plasmallm` has `tabId`, and `newTab: true` when a tab was opened for it |
| `session/new` | rule 1; with `agent`, a new tab in the back |
| `session/list` | the agent of the device's tab |
| `session/prompt`, `_session/steering`, `session/set_mode`, `session/set_config_option`, `_plasmallm/history` | the chat of the device's tab; for any other chat, `not_open_chat` naming that one. `session/cancel` still works for any tab's chat (13) |
| `_plasmallm/show_tab` | brings the tab to the front on the laptop only; the device loads its chat to follow it too |
| `_plasmallm/state` | per device: `sessionId`, `cwd`, `title`, `busy` of its tab; new `tabId` and `tabs[].devices`; `tabs[].front` is the window's front tab |
| `_plasmallm/turn` | `started`/`ended` of every tab's chat, with `tabId`; `stillRunning` only when the device itself left a chat mid-turn |
| `session/request_permission`, `_plasmallm/permission_resolved`, `_plasmallm/permission_elsewhere`, `_plasmallm/blast` | to the devices following the chat concerned, in any tab; a tablet action's `permission_elsewhere` (and its `permission_resolved`) also to the tablet's connection, whatever it follows |
| `_plasmallm/person_message` (new) | to the tablet's connection only: `{"sessionId": "a-chat", "tabId": "3f9a2c1e", "text": "🛑 stop"}`, for each message a person sent in a chat it doesn't follow, not for history replays; `text` is the message's text blocks joined |
| errors | the `sessionId` of `not_open_chat`, `open_elsewhere`, `close_failed`, `not_found` and `open_failed` names the device's own tab's chat; no new reasons |

## Changes in PlasmaLLM

- `src/phonehost.cpp:48`: `CompanionProtocolVersion` 25 (`OwnTabVersion`).
- `src/phonehost.h:175-202` `Client`: the followed tab and the one it waits
  on; `tabOf(client)` is that tab on 25, else `m_session`, still the front tab
  (`:388`). `:419-428`: permission keys, mode, options, turn and
  agent-stopped tracking become per tab.
- `phonehost.cpp:131-172` `setTabSessions`: connect every tab's signals that
  only `m_session` has today (`:228-256`), and move the followers of a tab
  that's gone. `:200-268` `setSession`: devices on 25 get only a state;
  today's `failOpening`, `settlePermission` and `leaveTurn` apply to older
  devices only.
- `:753` `viewers(session)`; `:791-798` answer at the tab that asked;
  `:802-822` `tabId` in `initialize`; `:887-1013` `session/list` and the
  chat methods use `tabOf(client)` (`:948` must not move a device).
- `:1025`: read `agent` for `session/load` and `resume` too, on 25.
- `:1016-1180` `openChat`/`openOtherChat`: on 25, no `chatWanted` (`:1032`);
  follow the tab with the chat (`tabSession`, `:1717`) or apply rule 1, that
  tab in place of `m_session`. `:1262-1304` `openAgentTab`: in the back,
  found in `m_tabSessions`, not by `m_session` (`:1291`). `:1341-1360`
  `show_tab`: a device on 25 stays.
- Per tab: `:1237` `waitForChat`, `:1381` `joinOpenChat`, `:1423`
  `finishOpening`, `:1448` `failOpening`, `:1487` `turnStarted` (+`tabId`),
  `:1577-1674` updates, turns (to every device on 25) and approvals, plus
  `person_message`; `:1676-1715` `onSessionStatus`, `:1754` `leaveTurn`,
  `:1815-1856` modes and options.
- `:1494-1573` `stateJson`/`sendState`: one state per device, `front`
  (`:1516`) the window's. `:310-352` `describeDevices`, `:363` `note()`: name
  and log to each device's tab. `src/phonehistory.cpp:207-259`,
  `src/phoneblast.cpp:36-66`, `src/phonetodo.cpp:46`: the device's tab.
- `src/phonehost.h:161` `tabWanted` gains a chat id and a `front` flag.
  `preview/Preview.qml:147-164` `openTab` calls `setCurrentIndex` (`:158`)
  only when `front` is set, and `:321` passes it. `:313-318` stays for older
  devices. `:426-518`: a phone mark on followed tabs.
- `docs/companion-protocol.md`: version 25; update "Tabs", "A chat another
  tab has", "Moving between chats", Errors, Extensions, Versions (its header
  still says "Current version: 23").
- Tests (`tests/tabs_test.py`, `tests/phone_test.py`): two companions on
  different tabs and a laptop switch that moves neither; rule 1; another
  agent's chat; a closed tab; `person_message`; a tablet action's approval in
  a tab the tablet doesn't follow; an older device behaving exactly as now.

## What DroidACP needs

- Declare 25 and check `protocol >= 25`; keep today's paths for an older
  PlasmaLLM.
- Tapping a person stays a `session/load` of its chat (`ChatScreen.kt:320`);
  on 25 the laptop stays. For a tab still starting (`sessionId: ""`), wait
  for the state to name its chat.
- Read the state's `tabId` as "my tab" where `front` stands for it now:
  `ChatState.kt:337` `frontTab`, `:350` `frontAgentId` (whose chats the Chats
  panel lists), `:315` `switchStopsWork`, `:324` `otherTabs`; the comment at
  `PlasmaLlm.kt:495-503`.
- On 25: `switchStopsWork` is always false, so no "this stops a working
  agent" warning; "opened in a new tab on the computer" on `newTab`;
  `noteMoved` only when its own tab's chat was replaced or the tab closed.
- Send `_meta.plasmallm.agent` on `session/load` and `resume`, from the
  bookmark or chat list it opened from, instead of `agentNeededFor` bringing
  a tab to the front.
- `_plasmallm/person_message` goes through `holdIfAsked` and
  `releaseIfAsked(elsewhere = true)` (`AgentController.kt:1575-1590`).
- Other tabs' turns stay out of the chat (`onHostTurn`, `:1873`). DroidACP
  found a bug there that 25 would expose: `turnByUser` is set from any
  chat's `started` before the chat is checked, so a back tab's turn could
  change whether "let the tablet go on" counts. On 25 it's set only for the
  chat shown; `userTurn()` stays for any chat's.
- After reconnecting, load the chat it showed only if a tab still has it;
  otherwise follow the front tab with a note, so a tab closed on the laptop
  doesn't come back.
- Later: notifications for other tabs, "Show on the computer" (`show_tab`),
  and a "Move with the computer" setting, off by default, that loads the
  front tab's chat when `front` changes (no protocol needed).
- Anything new on the phone's screen (a mark for the laptop's front tab in
  the Chats panel or the people strip) gets sketches first.

## Open questions for the user

DroidACP's view, from the phone's side, is in brackets; the choice is the
user's.

1. A chat no tab has: reuse the device's own tab when nobody else uses it
   (proposed), or always a new tab (simpler, but another agent process each)?
   (DroidACP: reuse, fewer agent processes.)
2. Tabs a phone opened: keep them until closed (proposed), close them when
   idle and unfollowed, or cap how many? (DroidACP: keep them; the phone can
   already close a tab.)
3. A tablet action's approval: to the devices following that chat plus the
   tablet (proposed), or to every phone too, since the laptop may be
   unattended? (DroidACP: the followers plus the tablet.)
4. The laptop: mark the tabs a phone follows? Still notify for a phone's turns?
   (DroidACP: the mark would be nice to have.)
5. `show_tab` from a phone: move only the laptop (proposed), or the phone too?
   And a "Move with the computer" setting in DroidACP? (DroidACP: only the
   laptop; the setting later, off by default.)
6. A tablet on an older DroidACP than the phone's: accept that a 🛑 typed in a
   tab the tablet doesn't show is missed until both are updated, or keep the
   phone on today's behaviour meanwhile? (DroidACP: accept it; both update
   from the same release, and the phone could warn when the tablet's
   DroidACP is older.)
