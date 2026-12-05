# Phone companion: PlasmaLLM hosts DroidACP

PlasmaLLM (on the laptop) lets DroidACP (on the phone or tablet) connect over
Tailscale, so you can carry on a PlasmaLLM chat, open another saved chat, or
start a new one, from wherever you are.

Status: **phase 1 is built** (PlasmaLLM side, `src/phonehost.*`, tested with
`tests/phone_test.py`). DroidACP connects to it as to `acp-bridge.js`,
without changes. First real use on 2026-11-24: an unchanged DroidACP on a
phone, over Tailscale, joined the chat open on the laptop and prompted it.
Phase 2 is built in DroidACP and being tried on the phone; phases 3 and 4
are not started.

## How it works

```
 phone / tablet                                laptop (screen may be locked)
┌───────────┐  WebSocket over Tailscale  ┌───────────────────┐  stdio  ┌───────────┐
│ DroidACP  │ ◀────────────────────────▶ │ PlasmaLLM         │ ◀─────▶ │ ACP agent │
└───────────┘  ACP (JSON-RPC 2.0)        │  phone host       │         │ (Claude)  │
                                         │  + its own window │         └───────────┘
                                         └───────────────────┘
```

- **The phone is a second screen for PlasmaLLM.** It joins PlasmaLLM's own
  connection to the agent, not a second agent process. It shows the chat open
  on the laptop, with its history, and whatever either side types or answers
  shows on both.
- **One agent process, so no tangled chats.** Two Claude processes writing to
  the same chat at once can tangle its history. Sharing PlasmaLLM's process
  rules that out.
- **Same protocol as `acp-bridge.js`.** Plain ACP over WebSocket (one JSON-RPC
  message per text frame) and the same `GET /droidacp/folders`. DroidACP
  connects to PlasmaLLM like to the bridge, without changes. Companion extras
  are ACP extensions (names starting with `_plasmallm/`), which other clients
  ignore.
- **Its own port, 8766** (the bridge uses 8765), so both can run on one
  computer.
- **`acp-bridge.js` stays in DroidACP**, for computers without PlasmaLLM
  (Windows or macOS without it, headless machines, Termux).

Decided (2026-11-24):

1. When a phone opens another chat, the laptop window opens it too: the
   phone is a second screen, not a separate chat.
2. Several devices at once (phone and tablet) are allowed; all see the same
   chat.
3. PlasmaLLM gets its own port (8766), and `acp-bridge.js` stays.

## Who may connect

- PlasmaLLM listens only on the laptop's Tailscale address (`tailscale ip -4`),
  never on Wi-Fi or other networks.
- For each connection it asks Tailscale who is on the other end
  (`tailscale whois --json <address>`). Tailscale knows this from the device's
  keys, so it can't be faked. A device signed in to **your** Tailscale account
  is let in. Anything else is refused and logged, such as a device someone
  shared into your tailnet, or a tagged device. No token or QR code is
  needed, so it works when you are away from the laptop. The account name is
  only compared, never logged or saved.
- Later, optional: a token for people without Tailscale (local network only),
  shown as a QR code at the laptop.

## Phase 1: PlasmaLLM hosts the phone (built)

- [x] **Phone host** (`src/phonehost.*`, Qt WebSockets).
  - It accepts on a QTcpServer and checks the peer with `tailscale whois`
    (cached for five minutes per address). If Tailscale isn't up yet, it
    tries again every 30 s.
  - It reads the request headers to tell the two kinds of request apart.
    `GET /droidacp/folders` is answered like the bridge (folder names only).
    A WebSocket upgrade is handed to `QWebSocketServer::handleConnection`.
  - `PLASMALLM_TAILSCALE_COMMAND` stands in for `tailscale` in tests.
- [x] **ACP towards the phone.** PlasmaLLM acts as the agent for the phone and
      passes things through `AgentSession`:
  - `initialize`: the agent's answer as PlasmaLLM got it, with no auth
    methods (signing in happens on the laptop), plus `_meta.plasmallm`
    (`version`, `sessionId`, `cwd`, `title`, `busy`). If the agent isn't
    running, PlasmaLLM starts it.
  - `authenticate`: accepted.
  - `session/new`: a connection's **first** `session/new` in the laptop's
    folder (or with no folder) **joins the chat open on the laptop**: the
    phone gets its history, then the answer. This is how an unchanged
    DroidACP lands in the laptop's chat. Later ones, or another folder,
    start a new chat on the laptop (switching its folder if needed). A
    companion that says so in `initialize` joins with `session/load`
    instead, so its New chat is always new (see the protocol).
  - `session/load` / `session/resume` of the chat open on the laptop: no
    agent call. `load` gets the chat's history, recorded as it came from the
    agent; `resume` gets none. For another chat, PlasmaLLM opens it (the
    laptop window follows) and the phone gets the history when it is open.
  - `session/list`: passed to the agent.
  - `session/prompt`: shown in the laptop window and sent, as if typed there.
    The other screens get the text as `user_message_chunk`s. The answer
    comes when the turn ends. Refused while a turn is running, and for a
    chat that isn't the one open on the laptop.
  - `session/cancel`, `session/set_mode`, `session/set_config_option`: passed
    through; other screens get `current_mode_update` / `config_option_update`.
  - `session/close`: the phone stops showing the chat; it stays open on the
    laptop.
  - `session/update` from the agent: to the laptop window (as before) and
    every phone showing that chat.
  - `session/request_permission`: to the laptop and every phone; the first
    answer wins. A phone that joins while one is waiting is asked too.
  - `fs/*` from the agent: still answered by PlasmaLLM. Other methods from
    a phone are refused (`-32601`).
  - If the agent process stops, the phones are disconnected (as the bridge
    does), and reconnect.
- [x] **History for late joiners.** `AgentSession` keeps the open chat's
      `session/update`s, live and replayed, with prompts as
      `user_message_chunk`s. Streamed text is merged per message. Very long
      chats keep their newest 45,000 to 50,000 entries.
- [x] **Settings and status.**
  - Settings → Phone access: on/off and the port (8766).
  - A phone icon in the header: the connected devices' names, and the status
    in its tooltip ("Listening on laptop:8766 (Tailscale, your devices
    only)", "Tailscale isn't running…", "Can't listen on port…"). Clicking
    it opens the settings.
  - Log lines for listening, connects, disconnects, refusals, prompts and
    answers from a phone.
- [x] **Tests.**
  - `tests/phone_test.py`, 42 checks, headless: refusals (other account,
    tagged, unknown), folders, joining, two devices, prompt and permission
    from the phone, late joiner, list, mode and options, another chat, load
    and resume, another folder, disconnects.
  - `tests/fake_tailscale.py`: loopback addresses as your devices or other
    people's.
  - Checked with the real `tailscale` on a spare port: it listens only on
    the Tailscale address, and the owner check lets this computer in.
  - DroidACP's own `BridgeIntegrationTest` couldn't run here: the Gradle
    plugins it pins aren't in this computer's offline Gradle cache. Worth
    running when DroidACP is next built (point `DROIDACP_BRIDGE_URL` at
    PlasmaLLM, with `bridge/mock-agent.js` as PlasmaLLM's agent command).
    Note that its token check doesn't apply, and that it hard-codes
    `/tmp/demo` as the project folder, which must exist.

### Companion extensions (for phase 2)

The protocol, with its `_plasmallm/` extensions and version number, is
described in [companion-protocol.md](companion-protocol.md) (version 1).
DroidACP checks `_meta.plasmallm.protocol` from `initialize` before using
an extension.

An unchanged DroidACP keeps showing an answered permission prompt (it
doesn't know `permission_resolved`); tapping it does nothing. When the
laptop switches chats, it keeps showing the old one, and a prompt there is
refused with "Plasma LLM has another chat open now…"; reconnecting follows
the laptop.

## Phase 2: DroidACP as the companion

Built in DroidACP on 2026-11-24 (its commit c6d5f02), everything below
except the side chat. It is being tried on the phone now, and items get
ticked once they have worked there. The first try: the phone joined the open
chat as a companion, and its prompt arrived.

- [x] **"PlasmaLLM on a computer"** in Add agent: only the laptop's Tailscale
      name (e.g. `my-laptop`; the Tailscale app on the phone lists it). The
      port defaults to 8766, and there is no token.
- [x] **On connect, open the laptop's current chat**: say "companion" in
      `initialize` (`_meta.plasmallm.protocol`), then `session/load` the
      `sessionId` it names. History and New chat are next to it; act on
      refusals by their `reason` (companion-protocol.md, Errors).
- [x] **Follow the laptop live:**
  - show messages typed there (`user_message_chunk` during a live turn;
    works, tried 2026-11-24);
  - show a busy state for turns started there (`_plasmallm/turn`; works:
    "Working (sent from another screen)…" and Stop, tried 2026-11-24);
  - close a permission prompt answered on the laptop
    (`_plasmallm/permission_resolved`; works, tried 2026-11-24);
  - follow when the laptop switches chats (`_plasmallm/state`: load the new
    `sessionId`, which replays from PlasmaLLM's record; works, tried
    2026-11-24: the laptop switched to another folder, where the chat was
    empty, and back, and the phone followed both ways, with the history).
- [ ] **The chat loses the newest messages after a permission prompt** (seen
      on the phone, 2026-11-24): once the prompt is answered or dismissed (on
      the phone or the laptop), the chat no longer follows its end, so you
      can't see the newest message or whether the agent is answering. The
      keyboard sliding away as the dialog closes may be what moves it. Keep
      following the end after the dialog and the keyboard close, if you were
      at the bottom before. Fixed in DroidACP c0d5e10 (it follows the end
      until you scroll up, also when the list is resized); to try.
- [ ] **"Working in" is empty after following a switch** (seen on the
      phone, 2026-11-24, DroidACP 0.1.25): when the laptop moved to a new,
      empty chat, the phone followed, but its welcome screen said "Working
      in" with no folder. PlasmaLLM sends the folder as `cwd` in
      `_plasmallm/state` (and `_meta.plasmallm.cwd` in `initialize`).
      Fixed in DroidACP cfa21a7 (release 0.1.26 or later); to try.
- [x] **Phone notification** when a turn finishes while DroidACP is in the
      background (it has notifications already). Works, tried 2026-11-24
      with a turn sent from the laptop: "Claude Agent finished" and the
      start of the reply; tapping it opens DroidACP on the chat.
- [ ] **Reply from the notification** (suggested 2026-11-24): a Reply
      button, as messaging apps have, that sends a prompt without opening
      the app. Through PlasmaLLM it goes to the chat the notification came
      from; if the laptop has moved to another chat (`not_open_chat`) or a
      turn is running (`busy`), the notification says so instead of losing
      the message. Built in DroidACP c0d5e10, with no protocol change.
      Works, tried 2026-11-24 with DroidACP 0.1.25: a reply typed in the
      notification arrived on the laptop. A bonus: with the phone paired in
      KDE Connect, the notification also shows on the KDE desktop, and its
      Reply works from there too (via the phone). Still to try: replying after the laptop switched chats.
- [x] **On a tablet** (tried 2026-11-24, an Android tablet in a floating
      window): it joined the open chat, its prompt arrived, and the reply
      and tool cards came live; the home-screen widget showed the reply
      too.
- [ ] **Tool names as PlasmaLLM shows them** (seen on the tablet,
      2026-11-24): an MCP tool's card says `mcp__plasmallm__read_log`, where
      PlasmaLLM says "read log · plasmallm". Small; cosmetic. DroidACP
      0.1.32 changes it; still to see on the phone.
- [ ] **The widget's Ask on a tablet** (tried 2026-11-24, TabDesk on a ZUI
      tablet): Ask opens the question box, but behind DroidACP's own
      floating window, so it looks as if nothing happened. The tablet opens
      the box full-screen, and floating windows stay above those. Fix in
      DroidACP: when the app is already open, Ask and the microphone bring
      its window to the front with the cursor in the message box.
- [ ] **Side chat** in a pull-up bottom sheet, like `/btw` (TASKLIST item
      17): a private fork of the chat, needing companion protocol 2.
- [ ] **The permission dialog** (seen on the phone, 2026-11-24): the diff's
      lines are cut off on the right, so you can't read the whole change
      before approving; wrap them or let them scroll sideways. And the file
      path shows twice (the tool's location, then the diff's own header).
      Tried 2026-11-24: the diff wraps and can be read, and approving on the
      phone works (the laptop's prompt closes); the path shown once is still
      to check.

## Phase 3: comfort

- [ ] **Start PlasmaLLM at login** with phone access on, so it is there when
      you are away. The laptop stays on; a locked screen doesn't matter.
- [ ] **Connected devices** in PlasmaLLM, with "Disconnect".
- [ ] **QR code at the laptop** for quick setup, and the token mode for
      networks without Tailscale.
- [ ] Also listen on the Tailscale IPv6 address (phones fall back to IPv4
      now, which works).

## Phase 4: DroidACP looks like PlasmaLLM on big screens

- [ ] **In landscape and on tablets:** the chat plus a side panel (files,
      changes, plan, to do, history), like PlasmaLLM. The phone layout stays as
      it is.
- [ ] **The home-screen widget stays a compact view** (status, last reply,
      Ask). Android widgets are drawn with RemoteViews: text, buttons and
      lists, but no text input or custom views, so the full UI lives in the
      app.
