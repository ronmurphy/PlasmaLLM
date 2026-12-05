# qmltermwidget in Plasma LLM

[qmltermwidget](https://github.com/Swordfish90/qmltermwidget) is Konsole's
terminal for Qt Quick (it powers cool-retro-term). Plasma LLM builds its own
copy for the Terminal tab, as the QML module `io.github.plasmallm.terminal`
(`QMLTermWidget`, `QMLTermSession`, `QMLTermScrollbar`). It has a different
name, so it can't clash with a `qmltermwidget` package that is also
installed.

- Upstream commit: `8913504fa2ebd220ebe7c680c32954e1b3c035c5` (2026-05-31).
- Copied: `lib/` (without the QWidget `qtermwidget.cpp` and `SearchBar.*`),
  the colour schemes and keyboard layouts, `src/QMLTermScrollbar.qml`, and
  the license files. Upstream's own build files and its plugin class are
  replaced by `CMakeLists.txt` and `src/registration.h`.
- Licenses: GPL-2.0-or-later, with some files under LGPL-2+ or BSD-3-Clause
  (see their headers and the LICENSE files), all compatible with Plasma LLM's
  GPL-2.0-or-later.
- Unix only: it runs the shell in a pty. The top-level CMakeLists.txt builds
  it only `if(UNIX)`; elsewhere the Terminal tab offers the system's
  terminal.

## Changes (each marked "Plasma LLM:" in the code)

- `KSession::lastLines(count)`: the last lines of text, scrollback **and
  screen**. Upstream's `history` stops at the screen's first line, so the app
  couldn't read what is on the screen, which the agent's terminal tools need.
  This one would be worth offering upstream.
- `KSession::outputReceived()`: a signal when the program writes something,
  so the app knows when output has settled.
- `TerminalDisplay::selectedText()` (a slot, so QML can call it): the
  selected text, so the agent can read what the user selected.
- `TerminalDisplay::setScreenWindow()` connects the screen's
  `selectionChanged` to the display, so `copyAvailable()` fires when the
  selection changes. Upstream never connected it, so the signal never
  fired; also worth offering upstream.
- `ksession.cpp`: no `setenv("TERM", "xterm")`. Upstream set it for the whole
  process, so every program the app started afterwards (the agent too) got
  TERM=xterm; the shell gets TERM=xterm-256color from `Pty` anyway.
- `tools.cpp`: colour schemes and keyboard layouts come from the module's
  resources (`:/qmltermwidget/…`) first. An unset `COLORSCHEMES_DIR` no
  longer means the current folder.
- `ksession.h`: `setEnvironment()` is `Q_INVOKABLE`, so the app can give a
  shell started plain its short prompt (`PS1`).
- `QMLTermScrollbar.qml`: imports nothing from the old module name, and uses
  the current `Connections` syntax.

To take a newer upstream: copy the same files over, then apply the changes
above again (search for "Plasma LLM:").
