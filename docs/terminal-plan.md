# A built-in terminal, shared with the agent

TASKLIST item 10. Researched and built 2026-11-24; what was built is at the
end ("Built"), the plan as first written comes before it.

## What we found

**Claude never asks the app to run commands.** ACP lets an agent run
commands in the client's terminals (`terminal/create`, `terminal/output`,
…), but Claude's adapter (claude-agent-acp 0.100) never calls them: Claude
Code runs its commands itself and only reports their output
(`_meta.terminal_output`), which PlasmaLLM already shows in the tool cards.
So the terminal can't be shared through ACP; it has to go through the app's
own tools (`src/mcpserver.*`, beside `screenshot` and `read_log`).

**Kognit** wrote its own terminal: a pseudo-terminal (`portable-pty`), a
VT parser (`vt100`) and a painted grid, about 950 lines of Rust. Its tabs:
your shell, an "Agent output" tab mirroring the commands Claude runs, and
live tabs for an ACP agent's commands.

**Terminal widgets for Qt Quick:**

| | qmltermwidget 2.0 | libvterm + our own code | Konsole / QMLKonsole |
|---|---|---|---|
| What | Konsole's emulator as a QML item (powers cool-retro-term) | a VT parser; we add the pty, painting, keys, selection | an app, and a QWidget part |
| Qt 6 | yes | (plain C) | – |
| Package | `extra/qmltermwidget`, ~1 MB, needs only qt6-declarative | `extra/libvterm`, 160 KB | – |
| License | GPL-2.0-or-later (like PlasmaLLM) | MIT | |
| Has | colours, scrollback, selection, copy/paste, search, fonts, colour schemes | only the parsing | |
| From QML | `session.history` (all the text), `sendText`, `sendKey`, `currentDir`, `foregroundProcessName`, `hasActiveProcess` | whatever we write | |
| Platforms | Linux, macOS; not Windows (Unix pty) | all, with Windows' ConPTY | |
| Work | small: a tab and the tools | ~1000 lines of C++ first | doesn't fit |

## Recommendation

**qmltermwidget**, as an optional extra: the Terminal tab loads it when it
is installed and otherwise says how to install it. The build doesn't need
it and `src/` stays Qt-only. It does everything a terminal should from day
one, and the agent can read and type through its QML API. For Windows
later (item 12), a libvterm + ConPTY version behind the same tab is the
fallback; decide that with item 12.

## What it would do

**Step 1: the terminal.**
- A Terminal side tab: your shell (`$SHELL`) in the project folder. New
  tabs open in the current folder. Several tabs (+), with closing. Light
  or dark to match the app; copy and paste with Ctrl+Shift+C/V.
- In both the widget and the window, like every side tab.
- This replaces item 3 (open Konsole here); a menu entry "Open in
  Konsole" could stay as a small extra.

**Step 2: shared with the agent** (new tools of the app):
- `terminal_read`: a tab's recent text, its folder and what is running in
  it, so the agent sees what you see: your build's error, a server's log.
- `terminal_send`: types a command, or keys like Ctrl+C, into a tab.
- The agent gets a tab of its own ("Agent") for long-running things (a dev
  server, a watcher): you see it live and can type into it too, and it reads
  it back later. Your own tabs are used only when you say so (a "Let the
  agent use this tab" switch on the tab), so it never types into what you are
  doing.
- The tools go through the usual permission prompt, like any tool.

**Step 3, later:** clickable file paths (open in the viewer), and a mark on
tabs the agent typed into. The phone doesn't get a terminal.

## Tests

- Headless: the tab open with a shell (`tests/headless.sh --side-tab …`), a
  screenshot.
- The mock agent calls `tool terminal_send {…}` then `tool terminal_read {}`
  and checks it sees the output.
- Without qmltermwidget, the tab shows the install hint.

## Open questions

1. Install qmltermwidget (`sudo pacman -S qmltermwidget`)?
2. May the agent type into your own tabs (when you allow it per tab), or
   only into its own?
3. Drop item 3, or keep "Open in Konsole" as a menu entry?

## Built (2026-11-24)

The user's answers: the agent asks which terminal it may type in, and the
answer is kept per project or for all projects; "Open in Terminal" stays as
the Windows solution until we build our own terminal.

- **qmltermwidget, our own copy.** The installed package's QML API can't read
  the screen (its `history` stops at the screen's first line), so the app
  builds its own copy with a `lastLines()` that can, as
  `io.github.plasmallm.terminal` (`3rdparty/qmltermwidget`, changes in its
  `README.plasmallm.md`). The package isn't needed. Unix only.
- **The Terminal tab** (`TerminalPane.qml`, `TerminalShell.qml`): shell tabs
  in the project folder, the agent's own "Agent" tab, a `{}` menu for this
  project's choice, and "Open in Terminal" (`FileUtils.openTerminal`: the
  desktop's terminal, Windows Terminal or cmd, macOS Terminal).
- **The tools** (`AgentSession::terminalTool`): `terminal_send`,
  `terminal_read`, `terminal_preference`; the pane answers through
  `terminalToolCalled` / `replyTerminalTool`. The choice: the
  `agentTerminal` setting ("ask", "yours", "own") and a per-folder value in
  the chat memory file.
- **Tests:** `tests/terminal_test.py` (12 checks).

Still to do (TASKLIST item 18): our own terminal for Windows (libvterm and
ConPTY), clickable file paths, a mark on tabs the agent typed in, offering
`lastLines()` upstream.
