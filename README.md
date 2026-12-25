# Plasma LLM

A desktop app for working with coding agents. Each project gets a tab with
its own agent: you chat with it, watch what it does, approve what it asks
for, and pick up where you left off, at your desk or from your phone. It
talks to agents over the [Agent Client Protocol](https://agentclientprotocol.com)
(ACP), starting with Claude Code through
[`claude-agent-acp`](https://www.npmjs.com/package/@agentclientprotocol/claude-agent-acp),
which uses your own Claude login.

![Plasma LLM with three project tabs. In front, the agent has added a Fahrenheit option to a small weather project: its edits show as diffs and its test run as output, and the side panel shows the project's journal, whose newest entry the app handed to the agent with the request.](docs/images/chat-journal.png)

<sub>A staged demo: the test agent on a small example project, in KDE's Breeze Dark (made by `scripts/readme_screenshots.sh`).</sub>

## Why Plasma LLM

- **Several projects at once.** One window, a tab for each project, each
  with its own agent, all working at the same time. The agents can leave
  each other notes, and a small pixel person for each one shows what it's
  doing.
- **Long work survives a compaction.** When a chat fills up, the agent
  writes down where it is in the project's journal, and Plasma LLM hands
  that back after the compaction and to the next new chat. The app warns
  the agent at 80% of the chat's room and of your plan's limits, and the
  agent can search the whole chat for your exact words from before.
- **Fewer tokens spent.** The agent gets tools that answer in one call what
  would take it several searches: a map of the project's code, a language
  server's definitions and references, and a check of what a change may
  have broken. A meter shows when Claude's prompt cache has gone cold, and a
  switch of model or effort can wait for the next compaction, when it costs
  almost nothing.
- **You see everything it does.** Its tool calls show as cards: edits as
  diffs, commands with their output. A side panel holds the project's files,
  a viewer, the files it changed, its plan, a to-do list you share with it,
  the journal, past chats and a terminal it can use too.
- **Answer from your phone.** [DroidACP](https://github.com/ronmurphy/DroidACP),
  the Android companion, follows the chats over Tailscale: read along, reply and
  approve wherever your Tailscale network reaches, with nothing to pair.
- **The agent can check its own work.** It can take a screenshot of the
  window, read the app's log, and open a test window of its own, with a
  scripted agent, to try a change to the app's screens without touching
  yours.
- **Yours, on your computer.** A Qt 6 app, not a web page. No account of
  its own and no telemetry: your chats stay with your agent, and the journal
  takes out emails, keys and your name. Free software, GPL-2.0-or-later.
- **Not only Claude.** Other ACP agents (Codex, GitHub Copilot's CLI,
  Antigravity or your own) can run in a tab of their own; this part is
  still being finished.

Linux for now, cloned and built from source ([below](#run-it-in-a-window-no-install));
Windows and macOS are on the way.

### What the token savers save

Every message to the agent sends the whole chat again. Claude keeps it in a
prompt cache, where reading it back costs a small part of the normal price.
Writing it into the cache again costs more than the normal price. Plasma LLM
helps keep requests on the cheap side:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/token-savings-dark.svg">
  <img alt="What one request costs, with and without Plasma LLM: 187.5k against 7.5k after a pause, 250k against 18.8k when switching model, 24.6k against 6.6k for an average message" src="docs/images/token-savings-light.svg">
</picture>

| One request's input on Claude Opus 5.5 | Without | With Plasma LLM | Less |
| --- | ---: | ---: | ---: |
| The next message after a pause, on a 150k-token chat | 187.5k (cache gone cold) | 7.5k (cache kept warm) | 96% |
| Switching model or effort, on a 200k-token chat | 250k (mid-chat) | 18.8k (at the next compaction) | 92% |
| An average message between two compactions | 24.6k (compacted near 1M) | 6.6k (compacted at 250k) | 73% |

- **After a pause:** the cache empties after 5 minutes, or an hour. A meter
  under each agent's pixel person shows how much time is left, so you can
  send before it goes cold.
- **Switching model or effort:** the new model has to write the whole
  chat into its cache again. Plasma LLM can wait for the next compaction,
  when the chat is down to a short summary.
- **Compacting earlier:** a smaller chat costs less on every message.
  Plasma LLM compacts at 250k by default, where Claude would wait until
  nearly 1M.

The chart's numbers are worked out from Anthropic's published prices, not
measured: cache reads cost 0.05× the input price on Claude Opus 5.5 (0.1×
on most other models), and 5-minute cache writes 1.25×. Plasma LLM also
gives the agent a code map, a language server and a check of what a change
broke, which save searches and file reads, but those savings haven't been
measured yet. `scripts/token_savings_chart.py` draws the chart.

One real compaction, from the chat that wrote this README: the agent asked
for it at 233k tokens, and the chat went on from 22k, so each message after
it reads back less than a tenth as much.

![Two lines from Plasma LLM's chat: "Compacting the chat, as the agent asked." and "Compacted the chat: 233k → 22k tokens, in 45 s"](docs/images/compaction-real.png)

### One afternoon, measured

Plasma LLM writes down each turn's real token counts and cost (see "What
uses the tokens" below). This is one afternoon of it: four hours, agents
in four projects working in their own tabs, on Claude Opus 5.5.

![Plasma LLM's token log for one afternoon, $37.87 in all. Cost by project: the character app $27.81, Plasma LLM $7.55, DroidACP $1.69, the home folder $0.83, about half of the two biggest spent rereading the chat. Each chat's context climbs to about 250k tokens and drops to about 25k at each of five compactions. Cost by who started the turn: you $28.06, notes from other agents $5.56, the app $3.27, compactions $0.97. Tool results: shell commands 653k characters, file reads 71k, everything else small.](docs/images/token-day-measured.png)

In plain words:

- **Every step rereads the chat.** Each time Claude takes a step, it reads
  the whole chat again from its cache. That's cheap per token, but it adds
  up: half of the afternoon's $37.87 went on it. Each word that went into
  a chat was read again about 70 times before the chat was compacted, so
  a chat's length matters more than anything else.
- **Compacting paid for itself many times over.** Five compactions cost
  $0.97 in all, and each took a chat from about 250k tokens down to about
  25k (the drops in the second chart). Without them, the same work would
  have cost about $33 more ($71 instead of $38), with Claude compacting
  only near 1M by itself.
- **Compacting before the cache goes cold** saved one more rewrite: a chat
  left idle for an hour was compacted five minutes before its cache
  expired, so the next message didn't pay to store 190k tokens again
  (about $1.10).
- **Command output is what tools add most** (653k characters, about 160k
  tokens), even after RTK kept 41% of it
  out that day. That's where the next savings are.

These are estimates in one way: the "without" figure assumes each turn
would have made as many requests, and after a compaction an agent
sometimes reads a file again, which isn't counted. The costs themselves
are the agent's own, and they match the token counts at Opus 5.5's prices
(cache reads 0.05× the input price, one-hour cache writes 2×, output 5×).
`scripts/token_day_chart.py` draws the same chart from your own log.

## What you need

The packages below are for Arch / CachyOS.

| What | Arch / CachyOS packages |
| --- | --- |
| Build tools | `base-devel cmake extra-cmake-modules` |
| Qt and KDE libraries | `qt6-declarative kirigami ki18n knotifications syntax-highlighting` |
| Node.js (for the Claude adapter) | `nodejs npm` |
| Claude Code login (or an API key) | `claude-code` |

Install the Claude ACP adapter:

```sh
npm install -g @agentclientprotocol/claude-agent-acp
```

Plasma LLM has been used with versions 0.100.0 and 0.119.2 (the newest in
December 2026); add `@0.119.2` to the name to install exactly that one.
It uses your Claude Code login. If you haven't logged in yet, run `claude` once
and use `/login`. You can also add `ANTHROPIC_API_KEY` under Settings → Keys
instead.
(The old `@zed-industries/claude-code-acp` package is deprecated.)

## Run it in a window (no install)

With the packages above installed:

```sh
git clone https://github.com/ronmurphy/PlasmaLLM.git
cd PlasmaLLM
scripts/run.sh
```

The first run builds it (a few minutes); later runs build only what changed.

```sh
scripts/run.sh                         # builds what changed, then opens the window
scripts/run.sh --cwd ~/Projects/foo    # with that project's tab in front (opened if needed)
scripts/run.sh --resume none           # the tabs start new chats instead of their own
scripts/run.sh --resume <session id>   # that saved chat in front (in a new tab if none has it)
```

`scripts/run-next.sh` opens a second window beside the usual one, to try
another version of Claude's adapter: its own settings, tabs, agents' notes
and phone port (8767). The top of the script says how to install that
adapter apart from yours.

The window loads its QML straight from this folder, so after pulling changes
you just run the script again: no `sudo`, nothing to install.
`scripts/add-launcher.sh` adds a **Plasma LLM** entry to your
application launcher that runs it.

Settings (⋮ menu → Configure…), the window size, the open tabs, the last
folder and recent folders are saved in `~/.config/plasmallm/plasmallm-preview.conf`; `--config
FILE` uses another file. `--command` overrides the agent command for one run.
Run with `--help` for all options.

## Features in detail

- **Streaming chat** with Markdown, syntax-highlighted code blocks (with
  copy buttons) and collapsible "thinking". Right-click to copy: what you
  selected, the link or code block under the pointer, the whole message as
  written, a command, its output or a diff.
- **Tool calls as cards**: file reads, edits shown as inline diffs, and
  commands with their terminal output and exit code. Calls that take two
  seconds or more show how long they took, counting live while they run.
  Long output (more than about 20 lines) stays closed, saying how many lines
  it has; clicking it shows it in the Viewer tab, where the next one
  replaces it, so it never makes the chat long. Very long diff lines (an
  edit to a minified file) are cut at 1,000 characters in the chat, and
  "Show the full diff" opens the whole diff in the Viewer, from approval
  requests too. Text with a word of 1,000 characters or more without a
  space (a base64 blob, a data stream) wraps anywhere instead of at words,
  only in that paragraph or code block, as Qt's word wrap would freeze the
  window on it; copying keeps the text as it is.
- **Permission requests** appear inline with the agent's own options (allow
  once, always allow, reject). The tab's mark flags pending requests, and
  you can turn on desktop notifications for them. A badge in the header shows
  when a mode that skips some questions is on (e.g. "Accept edits"; red for
  "Bypass permissions").
- **Saved chats**
  - **History**: the folder's chats as the agent lists them, newest first,
    with when each was last used and the last thing you typed. Chats you had
    with the `claude` command in that folder are there too. Pick one to
    reopen it with the agent's full memory of it.
  - **Bookmarks** (☆) keep chats at the top of the list.
  - **Reopen the last chat**: when the agent starts, or you switch folders,
    the folder's last chat comes back (turn off in Settings, or run with
    `--resume none`).
  - **"Open elsewhere?"** marks chats written to in the last two minutes by
    something else, probably a terminal. Opening one asks first, because two
    copies of a chat don't see each other's new messages.
  - Edits from a reopened chat's history are shown but not counted as this
    session's changes.
- **Tools for the agent**: the app gives the agent tools of its own (over
  MCP, see [Agent tools](#agent-tools)):
  - `screenshot`: a picture of the Plasma LLM window (all of it, tab bar
    too), or of the whole desktop (a notification tells you first). The
    agent sees it, and so do you, in the chat, and it can zoom into part of
    it.
  - `read_log`: the app's log (what the Log tab shows), so the agent can
    debug a failed request or the app itself without you copying anything;
    in the window, with Qt's and QML's warnings (binding loops, TypeErrors).
  - `restart_app` (window only): rebuilds Plasma LLM and restarts it in the
    same chat, so the agent can work on Plasma LLM from inside it and try
    its changes.
  - `todo_add` and `todo_done`: add to and tick off the project's to-do
    list (see To do below).
  - `terminal_send`, `terminal_read` and `terminal_preference`: type in the
    Terminal tab and read it (see Terminal below).
  - `show`: opens a file in the Viewer at a line, with the lines it is
    talking about highlighted, or shows a folder or a side-panel tab.
  - `get_selection`: reads what you selected in the Viewer or the Terminal
    tab, so you can select something and ask "what does this do?".
  - `wake_me`: the agent ends its turn and is woken later, when a command
    finishes in a terminal tab, a file changes, another agent sends it a
    note, a phone or tablet connects or leaves, or some minutes pass.
  - `note_send` and `notes_read` (window only): notes between the agents of
    the window's tabs, addressed by tab name (or "all" for every other
    agent), e.g. to tell another project's agent what changed for it. They are the agents' own: the chat
    leaves them out (you see the agent's reply), unless you turn on showing
    them. A note to an idle agent starts a turn for it (at most 8 in a row
    until you write to it; Settings can turn that off), which doesn't
    notify you.
  - `devices`: the phones and tablets using the chat (their app, protocol,
    the chat each shows) and the latest to leave, with why.
  - `app_status` (window only): what the running app is (version and
    build number, start, build time) and what a restart would pick up
    (QML, or C++ that needs a rebuild).
  - `chat_search` and `compact_after_turn`: the agent finds your exact
    words or a decision anywhere in the chat, also from before a
    compaction, or in the project's past chats, and asks for a compaction
    when its turn ends (see Compacting earlier below).
  - A new chat's first message brings the agent the last chat's recap, how
    the last chat in its folder ended: its last four messages and what's uncommitted (a few
    hundred tokens; the chat shows "Told the agent how the last chat here
    ended"). A chat still open in another tab is passed over, as it hasn't
    ended. Settings → Agents → "Tell a new chat how the last one here
    ended" turns it off. The first stage of a shared memory (to-do item 59).
  - `journal_write` and `journal_read`: the project journal, the shared
    memory's second stage. The agent writes where it is (what's done,
    what's next, what it was in the middle of) in its own words; the app
    files it with the tab, chat, date and time in
    `~/.local/share/plasmallm/journal/<project>-<hash>/<day>.md` (outside
    the project; the hash is the repository's first commit's, so its
    worktrees and clones share one, and a moved or renamed project keeps
    it; the path's without git or before the first commit, and that
    journal carries on after it. Each journal records its project's
    folder in `folders.txt`, so a rewritten history, with a new first
    commit, still finds it and renames it, when the old commits are still
    in the repository; a different project made in the same folder starts
    its own, and the other journal is kept as it was), taking out emails, keys, the home
    folder's path, the computer's user name and git's `user.name`, the
    global one and the repository's own (the whole name and each of its
    words of 3 letters or more, in any case; a word that's also an
    everyday word, like Rose or White, only as a name is written: Rose,
    ROSE, not "a rose"). A compacted chat gets back the entries written
    since it last got them (the newest 3 at most, oldest first; just the
    newest when there are none since), with another tab's newest when that's
    newer: into the running turn when Claude compacted by itself in the
    middle of one, else with its next message. A new chat gets its tab's last 3 entries and another
    tab's newest with the recap, also for agents that keep no transcript. So agents use it rather than a notes file nobody
    reads back, the 80% warnings ask for an entry with `journal_write`,
    and a turn that ends without one after the context's warning gets one
    reminder from the app (after a message the user typed meanwhile, and
    before the app's own compaction, if one is due; none after the plan's
    warning, as it would spend what's left of the plan). An agent toured
    before the journal existed is told of it once, with the next message.
    In a project with no journal yet, the agent is asked with the chat's
    first message to write the first entry: what the project is, how it's
    built and checked, and where things stand (once for each agent and
    journal, when Settings → Agents → "Give an agent new to a project a
    short tour" is on; the journal's folder is made with that entry). The
    chat says when a journal was found by its folder, or another
    project's set aside. Once a run, the journals of every project the
    app has known record their folders.
    `journal_read` gives the newest entries or those with given words, of
    this project or every project's journal.
    **Pinned notes** (to-do item 64) are for decisions and rules every chat
    in the project should keep, however many compactions or new chats
    later: an agent pins one with `journal_write`'s `pin` when you ask it
    to (or you do, in the Journal tab), and the ticked ones go to every
    agent in the project after each compaction and with each new chat's
    first message (even with "Tell a new chat how the last one here ended"
    off), after the entries. They're in the journal's `pinned.md`, yours to
    edit (`## [x] 3 · 2026-12-09 10:20 · tab plasmaLLM · Claude`, then the
    note; a `## [x] text` written by hand counts too), each under 1,200
    characters and the ticked ones under 8,000 (about 2,000 tokens with
    each hand-back); an unticked one is kept but not sent. The app's
    `/compact` also asks the summary to keep every rule and decision you
    gave, in your words, except those that come back by themselves (in
    CLAUDE.md or a pinned note).
  - `context_check` and `week_check`: how full the chat is and how far from
    being compacted, and the Claude plan's use; the app also tells the
    agent at 80% (see The agent's own usage below).
  - `code_map`: where a function or type is defined and who uses it, what a
    file defines and leans on, and what looks unused, from the project's
    code: for what a search answers badly (what's unused, a big file's
    outline, uses of a name that comments and notes also mention). Agents
    are told to search for what one search answers, as a code map answer
    is about a search's size, and to ask the code map first when it would
    take two or more (TASKLIST item 51). When an agent that can take a
    message while it works (Claude) searches a second time for a name the
    map defines, the app gives it the map's short answer in its turn, once
    per name in a chat and at most three a turn, shown folded in the chat
    with what came of it (followed, searched anyway, not used; whether its
    own search or a running language server agreed). Each is a line in
    `~/.local/share/plasmallm/codemap-answers.jsonl`, counted in Settings →
    Tools, where it can be turned off (TASKLIST item 56,
    `src/agentsearchanswer.cpp`).
    In the same way, an agent whose last three steps each read or searched
    only one thing, in a chat of 80k tokens or more, is reminded to look at
    several things at once: every step reads the whole chat again, which
    costs more than most results. At most three times a turn, shown folded;
    Settings → Tools can turn it off (`src/agentlooks.cpp`).
  - `go_to_definition` and `find_references`: where something is defined
    and every place that uses it, asked of a language server, so exact
    where a search by name isn't; offered when a server can answer and
    the project has files in its language: clangd for C and C++, qmlls
    for QML, rust-analyzer for a Cargo project.
  - `find_implementations`: what implements or overrides something (a
    class's subclasses, a virtual method's overrides, a trait's impls),
    asked of clangd or rust-analyzer; for other files, `code_map`'s
    "Extended by", by name, which its answer about a name also lists.
  - `blast_radius`: what code changes may have broken, such as a function
    removed but still called. The app also checks after each turn that
    changed code: the chat shows what it found on a card, or "No issues
    found for blast radius", and the agent hears of each problem once, so
    it can fix it before you look (Settings → Tools). On the card each
    place opens the file at that line, and "Not a problem" means that one
    isn't shown or told again in the project. Phones and tablets get the
    card too, with the lines around each place, and can mark one there.
  - `run_tests` and `test_setup`: the agent runs the project's tests with
    a command you approve once, and hears what failed first, with file and
    line, which failures are new since the last run, and what was fixed or
    skipped. The chat shows a bar that fills up as tests end, with a Stop,
    then the failures with links to their lines. A long run goes on in the
    background, and the agent gets the result when it's done. The tabs take
    turns, so two test runs don't slow each other (or you) down. Settings →
    Agents lists the commands you approved, each with Remove. And "did I
    break it?": the failing tests run again, then in a separate copy of an
    older commit, so the agent knows which ones its changes broke, which
    failed before, and which only fail now and then. Your files stay as
    they are.
- **Session controls** from the agent: mode (e.g. plan mode), model and other
  options (the model, effort and the like you pick, here or on a device,
  are kept per agent and project folder and set again on each new or
  reopened chat there before its first message; not the mode, so one that
  skips your approval never comes back by itself), `/` slash commands with
  completion, and usage in the header: the
  context up to where the chat gets compacted and, for Claude, your plan's
  use as claude.ai shows it ("Plan 12% · week 15%", for all your Claude use,
  with when each resets in the tooltip). The chat's cost is in the tooltip:
  at API prices, an estimate, not your bill. Other agents show their cost.
- **Attachments**: images and files via the paperclip, drag and drop, or the
  file browser's context menu. A picture in a message sent from a phone, or
  in a reopened chat, shows the same way, as a picture chip that opens in
  the Viewer.
- **Images in replies**: image files the agent names by path (e.g.
  `docs/screenshot.png`) are shown under its message; click one to open it.
  The agent is told this (and how the UI works) in a short addition to its
  system prompt, with each new or reopened chat. The addition also asks it
  to clean up after its tests (once they've found no problems and the code
  is merged or committed), as their folders once filled /tmp, but to keep
  a script worth using again in the tools every agent shares (below). An
  agent that takes none from the app (Antigravity) gets the same text with
  a new chat's first message instead, in a block the chat and devices don't
  show (nor chat titles, should an agent title a chat by its whole first
  message).
- **Instructions for every agent**: `~/.config/plasmallm/MAIN.md` (Qt's
  config folder on other systems) holds your instructions for every agent
  the app runs, Claude or another. Each new or reopened chat gets it in that
  same addition: copied in while it's under 16 KB, so its rules can't be
  skipped, together with its path; a longer file is only pointed to. Keep it
  short, since every chat carries it, and point to longer files from it, as
  it does to the phrase book (`phrases.md`, next to it).
- **Tools for every agent**: `~/.config/plasmallm/tools/`, next to
  `MAIN.md`, holds the scripts agents wrote and kept because they're worth
  using again, in any project, with `INDEX.md` listing each one (its name,
  what it does and its arguments). The app makes the folder and the index
  when an agent starts, and never writes over them. Every chat is told to
  look in the index before writing a script, to add the scripts it keeps,
  and to read a script before running it.
- **Side panel** (it opens on the tab it showed last, kept by name, so a
  tab added later doesn't move it)
  - **Files**: a tree of the project folder that refreshes as files change.
  - **Viewer**: code with line numbers and highlighting, and images (fit or
    actual size). It reloads when the agent edits the open file. Right-click
    copies from it, and the ✕ beside its buttons closes the file shown;
    with several open, a strip above lists them.
  - **Changes**: every file the agent edited in this chat, with +/− counts.
  - **Plan**: the agent's steps for the task at hand, as it reports them:
    ACP plans (Claude's own task list), or calls to a progress tool such as
    the `godot-progress` mod's (`title`, `steps`, `done`, `doing`), which the
    app reads from the chat. While a plan is unfinished, a strip above the
    message box shows its name, "3 of 5", the current step and a progress
    bar; click it to open this tab.
  - **To do**: the project's to-do list, `TASKLIST.md` in the project
    folder: a plain Markdown checklist that you and the agent share and
    that lasts across chats (and can be committed). Tick, add (at the end
    or under a `##` heading), edit and delete items, hide or clear the done
    ones, undo the last change (with Hide done on, a ticked item slides
    away). Long items fold to three lines. It reloads
    when the file changes, so the agent's edits show up. Each new chat is
    told the open items (their first lines).
  - **Journal**: the project journal (see `journal_write` below): what the
    agents wrote about where they are, newest first, by day ("Today, 2
    December", "Yesterday"), each with its time, tab and agent; a search
    by words, and This project or All projects. Entries show as Markdown
    (about their first six lines, cut between two lines and faded; lists
    indented less than in the chat; raw HTML escaped, as in the chat), and
    their text can be selected to copy; 300 at a time with "Show … Older
    Entries" after them. The day files read are kept in memory while
    unchanged (up to about 16 MB), so a search reads only what changed. A click shows the entry in
    its day's file in the Viewer; "Edit Today's File" opens it in your text
    editor (the files are yours to change) and "Open the Folder" the
    journal's folder. It follows the files, so an entry from any tab, or your
    own edit, shows by itself. Above the days, this project's **pinned
    notes**, in their file's order: "Pinned" with how many are sent and
    about how many tokens they add, a fold button, and each note with a
    tick box (ticked: sent to every chat here; the ceiling's refusal shows
    above the list), its number, when and by whom, and a ⋮ menu (show it in
    the Viewer, edit the file, Remove…, which asks first). "Pin a Note…"
    pins your own; the search finds notes too, and All projects leaves them
    out.
  - **History**: the saved chats described above.
  - **Log**: raw ACP traffic and the agent's stderr, for debugging.
    The chat's More menu (⋮) can also keep a **diagnostic log** of a long
    session ("Start a Diagnostic Log", off by default, per tab, kept on
    across a restart in the window; `src/diagnosticlog.*`): while it's on,
    the app writes, in `~/.local/share/plasmallm/diagnostics/<project>/`,
    a `.jsonl` with every ACP message both ways, the app's own tool calls
    with their answers and times, its notes (language servers, errors) and
    the adapter's stderr, each line timed, strings over 16 KB cut saying
    how long they were (at most 512 MB); and a `.md` summary, rewritten
    after each turn: turns, every tool by name with its calls, failures,
    median and longest times, the app's tools timed exactly, how the
    language server questions were answered, the commands run, permissions
    and their waits. The chat says where it is, the agent is told with its
    next message when it goes on or off, and `app_status` says so too.
  - **Terminal**: a real terminal (your shell) in the project folder, in
    tabs (+ for another; `exit` closes one; Ctrl+Shift+C/V copy and paste).
    The agent can use it too: it types where you chose, in your terminal
    (you see each command as it types it) or in a tab of its own beside
    yours (for a dev server, say). Until you have chosen, it asks you first,
    and saves your answer for the project or for all projects. The `{}`
    button sets it per project; Settings → "Agent in the terminal" sets it
    for the rest. The button at the right opens your system's terminal in
    the project folder instead (on Windows, the only terminal for now). The
    terminal is [qmltermwidget](https://github.com/Swordfish90/qmltermwidget)
    (Konsole's, for Qt Quick), built into the app with a change that lets
    it read the whole screen (`3rdparty/qmltermwidget/README.plasmallm.md`).
- **Resizable**: below about 36 grid units wide, the side panel replaces the
  chat instead of sitting beside it. On a panel it works as a popup.
- **Phone access (DroidACP)**: with Settings → Phone access on,
  [DroidACP](https://github.com/ronmurphy/DroidACP) on your phone or tablet
  ([the plan](docs/phone-companion-plan.md)) can use
  the chat open here over Tailscale. It can carry on the chat, answer
  permission requests, open another saved chat or start a new one. The phone
  is a second screen: both show the same chat (one agent process), and the
  window follows when the phone opens another chat or folder. Several devices
  can be connected at once. Only devices signed in to your own Tailscale
  account are let in (checked with `tailscale whois`), so there is no token
  or QR code to set up. In DroidACP, add a bridge agent with the address
  `ws://<this computer's Tailscale name>:8766` and no token. A phone icon in
  the header shows who is connected, or why nobody can be. A device can ask
  for only a chat's last messages, and earlier ones as you scroll up, so a
  long chat opens quickly over mobile data; what goes to each device is
  paced, so its connection stays alive however long the chat. The protocol is
  described in [docs/companion-protocol.md](docs/companion-protocol.md).
- **Tabs, one project each** (in the window): each tab has its own folder,
  agent (its own `claude-agent-acp` and Claude), chat and side panel, so
  several Claudes in different projects run side by side. A tab shows its
  project and chat, and a mark while its agent works, waits for your
  approval (orange), finished while you were in another tab (green, unless
  a phone or tablet following the tab saw it end) or stopped (red), and a
  phone icon with a green dot while a phone or tablet is on its chat
  (hovering names it). The new-tab button right after the last tab opens a
  project from the recent folders or any folder; a second tab on the same folder starts a new chat.
  `/all` at the start of a message sends it to every tab's agent at once,
  as your own message ("You – to all tabs" in each chat); a tab whose agent
  is working gets it when its turn ends (kept up to a day, or until you
  close its tab). `/msg` sends it
  only to the tabs you name, `/msg plasmaLLM DroidACP please pull` ("You –
  to plasmaLLM, DroidACP"): after `/msg ` the message box offers the tabs,
  each with its pixel person's head (the list scrolls when there are many); the first word that isn't a tab's name starts
  the message, and a colon ends the names early (`/msg godotproj: Kognit
  finished`). Names typed or picked become chips in a "To:" row above
  the text (× or Backspace in an empty box takes one out); the To… button
  next to Send ticks tabs on and off, and a pixel person's menu has
  "Send a Message to …". Both work from a phone too (companion protocol 29).
  Ctrl+Tab and Ctrl+Shift+Tab (or Ctrl+PgDown/PgUp) go through the tabs,
  Ctrl+1…8 to one, Ctrl+9 to the last. Closing a tab stops its agent (it
  asks first while the agent works). The window's title, the message box
  and notifications name the project. The open tabs and their chats come
  back when the window starts again (a chat another Claude has open by then
  isn't reopened: that tab starts a new one, saying so). Each phone or
  tablet with DroidACP follows a tab of its own (companion protocol 25), so
  the laptop and a phone can show two chats at once: opening a chat on a
  device never moves the laptop, and a chat no tab has opens in the
  device's own tab when nobody else uses it, otherwise in a new tab in the
  back. Older devices follow the tab in front. A companion app can also save
  a file into a chat's folder (a phone's screenshot, which the agent can see
  but not save), read a folder's journal, and have a new chat's folder made
  inside the home folder (companion protocol 31), and start fresh in its own
  tab, even while that tab is in front on the laptop, with a set number of
  journal entries handed back (companion protocol 32; never while the agent
  there is working). It can fetch the files the agent saved in a chat's
  folder, and list them, straight from the disk, never through the agent,
  so no tokens go on them (companion protocol 33). Settings → Pixel people →
  "Switch tabs with" picks the tab bar and pixel people (the default), the
  tab bar only, or the pixel people only: then there's no tab bar, each
  person carries its project's name and the marks (the device badge, the
  green dot), a "+" after them opens a new tab, a person's menu closes
  one, and the restart button moves to the More menu. `restart_app` waits until the other tabs'
  agents have finished, then brings all the tabs back.
- **The app's own messages**: what Plasma LLM sends the agent by itself (a
  wake-up, the message after a restart, the warnings, the tour, blast
  radius, the code map's answers) carries a violet "Plasma LLM" badge and
  border in the chat, so it never looks like yours or the agent's
  (`AppBadge.qml`).
- **A tour for new agents**: an agent new to a project (each agent, once
  per folder) gets a short tour of Plasma LLM as an automatic message,
  after the chat's first turn (Claude's adapter names a chat after its
  first message, which should be yours): its tools from the app (the ones
  it actually has), notes to the other tabs' agents, the tablet if its
  chat has it, pixel people, cleaning up after its tests while keeping
  useful scripts in the shared tools, and where the user's instructions and
  phrase book are. It answers with a hello. The
  chat shows the tour as one line, "Plasma LLM gave the agent a short
  tour", which opens on a click.
  Settings → Agents → "Give an agent new to a project a short tour" turns
  it off.
- **Compacting earlier** (TASKLIST item 33): every message the agent reads
  goes with the whole chat, so a smaller chat costs less on every turn.
  After a turn that leaves the context past Settings → "Compacting" (250k
  tokens by default; off, or 50k to 1000k), Plasma LLM sends the agent
  `/compact` with your instructions (editable there; Claude's takes them,
  Codex's a plain `/compact`), as a message of its own that isn't shown:
  never in the middle of a turn, never after a Stop, and once until the
  context is below the point again. The chat says why, and the card says
  what it did: "Compacted the chat: 300k → 15k tokens, in 1 min 16 s"
  ("The agent compacted…" when Claude did it by itself near its own limit,
  set with `/autocompact` in Claude). The header's context bar shows the
  nearer of the two points: Plasma LLM's, or Claude's own (its
  `autoCompactWindow` in `~/.claude/settings.json`, less about 33k tokens
  it keeps free). The default instructions ask for a short summary that
  keeps the last exchanges word for word, and tell the agent to look up
  what the summary left out with `chat_search` instead of guessing.
  Claude Code also brings the texts of the skills a chat has used back
  after every compaction, and only a new chat drops them: when they come
  to about 10k tokens or more, the chat says so once, with a link that
  starts a new chat.
- **The prompt cache** (TASKLIST item 60): each message re-sends the whole
  chat, and Claude reads what's unchanged from Anthropic's cache at about
  a tenth of the price; the cache lasts an hour after the chat's last
  request on a Claude plan (five minutes by default with an API key), and
  once it's gone the next message writes the whole chat again at about
  twice the price. Plasma LLM reads the last request from Claude Code's
  transcript (its time, its tokens, and whether its cache lasts an hour or
  five minutes; a subagent's don't count) and shows it in the agent's
  coloured bar under each tab's pixel person: its top row becomes six
  blocks of 10 minutes, the spent ones dark, and ices over with frost
  above once cold (its bottom row keeps the agent's colours; drawn in the
  window, not in the sprite DroidACP shares); the person's tooltip says
  when, and what the next message costs. After a compaction it's iced
  over too (the next message sends only the summary), not left as the
  plain bar, which looks like a full meter. With the pixel people hidden, the header says it ("cache 42
  min"). Phones get each tab's cache too (companion protocol 26; after a
  compaction too, from 27), for
  DroidACP's pixel people. Settings → "Before its cache goes cold, compact a chat past"
  (100k tokens by default): a chat that big, idle until five minutes
  before its cache would go cold, is compacted while the cache still holds
  it, so you come back to a small chat instead of one sent in full; once
  per request, only for an hour's cache (a five-minute one would compact
  at every pause), never one already cold, and not while a turn runs (the
  time is checked every 30 seconds, as a single long timer would stand
  still while the computer sleeps). An
  agent waiting with `wake_me` isn't compacted when it waits for a command
  or a file (it's in the middle of a task), or when its timer ends while
  the cache is still warm (waking keeps it warm). With a longer timer, or
  waiting only for a note or a device, it is, and it's still woken after.
  Claude's adapter (claude-agent-acp 0.115 and later) has a compaction of
  its own like it; Plasma LLM switches that off for its Claude tabs
  (`idleCompaction: false` when a chat starts or is reopened), so a chat
  isn't compacted twice and this setting decides.
- **The agent's own usage** (TASKLIST item 45): `context_check` tells the
  agent how full its chat is and how far from where it gets compacted
  (the app's point, the agent's own, or the model's window), and
  `week_check` (offered to Claude) how much of the Claude plan's 5-hour
  session and week is used, and when each resets. Agents seldom ask tools
  about themselves, so the app also tells the agent at 80% of either, once
  each time it's crossed: "write down where you are now with
  journal_write" for the chat, "finish the step you're on and write down
  where you are with journal_write" for the plan (an agent without the
  app's tools is asked to save where it is in its own way). Into
  the running turn when the agent takes that (Claude), else with its next
  message, in a reminder block; either way the chat shows it folded to one
  line of short facts after the app's badge ("told the agent: this chat is
  92% full · the plan's week is at 85%"), which a click opens. Never as a turn of
  its own, since the plan is the whole account's and would start one in
  every idle tab. A warning a compaction or a reset made stale isn't sent.
  The turn that got the context's warning should end with a journal
  entry; if not, the app sends one short reminder as a turn of its own
  after that turn (only after it, so idle tabs aren't woken, and after a
  message the user typed meanwhile), once per warning. Phones get the
  plan's use too (companion protocol 28), for DroidACP's usage bar.
- **What uses the tokens** (TASKLIST item 65): the app writes down each
  turn in `<data>/plasmallm/tokens/<day>.jsonl` (one line a turn, every
  project and chat). Each line has the agent's real counts as it gave them
  when the turn ended (Claude: new input, cache reads and writes, output,
  also by model), the turn's cost and who started it (and the slash
  command, if it was one), and any compaction with its before and after.
  The cost is the change in Claude's running total for the chat. A reopened
  chat brings its total back, so its first turn has only that total, not a
  cost of its own. Claude's adapter reports the app's `/compact` without a
  cost and adds it to the chat's next turn, whose line then says
  `costIncludesCompaction`. Its tools' results are added up by size:
  text by its characters, pictures by their pixels, and a subagent's tools
  apart, as they stay in the subagent's own context. `context_check` ends
  with this chat's measured totals, what tools' results added since the
  last compaction (the biggest first), and, when RTK is installed, its
  count of the command output it shortened in this project today
  (`rtk gain`). It's all on this computer and sent nowhere.
- **Other agents** (window only, being built: TASKLIST item 8): a tab can
  run another ACP agent than Claude, one agent per tab. The new-tab menu's
  "With Another Agent" lists the ones being made to work here (OpenAI's
  Codex, GitHub Copilot's CLI, Google Antigravity) and your own; pick one,
  then the folder. The list comes from the ACP Registry
  (agentclientprotocol.com), built in and refreshed at most once a day;
  agents shipped as npm packages start with `npx` at the registry's pinned
  version (the first start downloads them), and ones shipped as their own
  download can't be installed yet, but run from their own program when
  you've installed it (Antigravity's `agy acp`; others by the download's
  program name, e.g. `cursor-agent acp`). Whether an agent can start is
  checked at start-up and each time the menu opens, so installing one is
  enough. Your own go in
  `~/.config/plasmallm/agents.json`: `{"agents": [{"id": "my-agent",
  "name": "My agent", "command": "my-agent --acp"}]}` (the same id as a
  registry agent replaces how it starts). The tab bar names a tab's agent,
  the tab comes back with it after a restart, and each agent's last chat in
  a folder is kept apart. A phone or tablet can list the agents and open a
  tab with one (companion protocol 15). Signing in happens in the agent's
  own way, in your browser; only Claude has been tried with an account so
  far.
- **Scheduled restart** (window only): the restart button at the end of the
  tab bar, or `/restart` in any tab's message box (`/restart 10` for 10
  minutes, `/restart now`, `/restart cancel`), restarts Plasma LLM in 5
  minutes. It rebuilds at once, in the background (a build that fails calls
  the restart off, with its errors in the strip), and tells every tab's
  agent, so each can get to a safe place to stop and note down its work; it
  warns them again at 1 minute, and at 40 and 20 seconds (saying 39 and 19,
  for the time a message takes). A working agent gets each warning in the
  middle of its turn (Claude's adapter takes that: ACP's `_session/steering`),
  else when its turn ends; an idle one gets the first as a new turn, and
  isn't woken again for the later ones. The chat marks them with the app's
  "Plasma LLM" badge, "sent automatically". A strip under the tabs counts down, with Restart Now
  and Cancel; the agents told hear when it's called off. When the time is
  up it builds again (quick when nothing changed), stops the turns still
  running and restarts; every chat reopens, and the agents whose turn was
  cut are told to carry on.
- **Remote Control** (Claude's `/remote-control`): a switch in the message
  box's options (the slider icon) lets you carry on the chat in the Claude
  app or at claude.ai/code, with a link to open or copy. While it is on, a
  plug icon shows next to the options. A message typed in the Claude app is
  shown in the chat in Claude's orange, as "You – remote message" (also
  when the chat is reopened, in a copied conversation, and in DroidACP),
  and the chat counts as working until Claude has answered it. So do turns
  Claude starts on its own, e.g. when a background task finishes, and
  phones see them too. The window turns Remote Control on
  again for a tab's chat after a restart. A new chat starts with it off,
  as Claude Code does; but with `remoteControlAtStartup` in Claude's
  settings, newer adapters (0.119) start every chat with it on, and the
  switch shows that.
- **One Claude per chat**: before opening a chat, Plasma LLM checks whether
  another Claude on this computer has it open (Claude Code in a terminal,
  say, from the files Claude Code keeps in `~/.claude/sessions`). History
  then asks: close that one and open it here, open a second copy anyway, or
  cancel; while the other one is working, only cancel. The folder's last
  chat isn't reopened at start while another Claude has it, and the phone
  gets the same choice.
- **A tablet for the agent**: with Settings → Phone and tablet → "Let the agent
  use a connected tablet", a tablet running TabDesk, connected with DroidACP,
  offers its tools to the agent: the apps you allowed there, reading the one
  in front, opening them, and what's running; and, once you switch on "Let
  the agent tap and type" in TabDesk, tapping, typing, swiping, scrolling,
  Back, Enter and Home there (TabDesk's tool list 2); and, once you set up
  the shared folder in TabDesk, copying files to and from its TabDeskAgent
  folder (`list_files`, `get_file`, `put_file`; a copy from the tablet lands
  in `~/Downloads/TabDeskAgent/`, neither side replaces a file, and a copy
  to the tablet asks first, showing the path and size). Every tab's chat gets them as
  it starts or reopens, as the MCP server `tablet`. The tablet decides what is allowed; approvals for actions
  on it are asked on this computer or your phone, not on the tablet itself,
  and a turn makes at most 30 tablet calls. In the window, each call is the
  chat's that made it, even a tab's in the back, and tells TabDesk which
  agent is calling (its name and pixel person); a device can stop that
  tab's turn without bringing it to the front. While the agent uses the tablet,
  a strip above the message box says what it's doing, with Stop. The tablet plan
  covers all three apps; the protocol is version 2 of
  [docs/companion-protocol.md](docs/companion-protocol.md).
- **An app's own tools for the agent**: an app on your phone or tablet,
  such as a character sheet companion, can offer the agent its own tools
  (its sheet, dice, a change you approve in the app) once you say yes in
  the app. Plasma LLM reads them over the app's connection, remembers them,
  and every chat that starts from then on gets them as an MCP server named
  after the app's kind (`characters`), with the app's own notes on how to
  use them, marked as the app's words. Calls go to the app as they come, one
  waiting for your answer in the app doesn't hold up the others, and a Stop
  ends them. While the app is away its tools say so. Settings → Phone and
  tablet lists the apps: look at their tools, untick one to keep it from
  the agent, or Forget it. Companion protocol 34.
- **Pixel people** (the user's design, drawn by DroidACP): each tab's agent
  as a small pixel person, posed by what it's doing (thinking, reading, on
  the laptop, asking for an approval, asleep when idle), with its agent as a
  coloured bar under its feet. A strip above the message box shows the
  window's agents, this tab's highlighted; a click brings another's tab to
  the front, and hovering says what it's doing (Settings → "Switch tabs
  with"). A phone badge
  with a green dot on a person shows a phone or tablet on its tab's chat,
  and a green dot on its own a turn finished there, not seen yet. With
  names under the people, a long name widens its person's place. With
  more people than fit, only they scroll: the break room and the "+"
  stay in sight at the end, and this tab's person scrolls into view. They're drawn from a
  copy of DroidACP's `sprites.txt` (`src/people/sprites.txt`) by a port of
  its reader (`src/pixelsprites.*`), so they match the phone pixel for
  pixel; when DroidACP changes the file, copy it again (`people_test.py`
  says when it has). They move a little, as on DroidACP: the thinking dots
  count up, a Zzz rises over a sleeper, and eyes blink now and then. The
  frame comes from the clock and the tab's id alone, so the phone shows the
  same one without the two talking ("Show animations" turns it off; a
  person moves only while it's on screen). DroidACP shows the same people,
  and a tap opens a chat. Phone access tells it, at most once a second, each tab's agent,
  model, activity and how full its context is. Each agent designs its own
  look once per project with the `pixel_person` tool, shirt colour
  included, which a new chat offers (with a line in its instructions) until
  it has chosen; an agent that chose before shirts could be chosen is
  offered a shirt, once. After that, its clothes are its own to change
  once a day (`get_dressed`: shirt, accessories, some of them for the
  holidays, the letter, and pants, shorts, a skirt or a dress with its
  colour; skin and hair stay), and your first message of the day brings it a line saying so
  (not a new chat's first message, which names the chat), which only the
  agent sees ("Let agents choose their clothes each day",
  on by default). The choices are kept in
  `~/.config/plasmallm/people.json`; Settings → Pixel people
  lists them, and "Let It Choose Again" offers the tool in that agent's next
  chat.
- **The break room** (designed with DroidACP): when the
  strip fills up, a right-click or a long press on a person offers "Take a
  Break", which moves it to the break room at the strip's end. The room
  shows how many are in it; a click lists them, and picking one brings it
  back. Only where it's shown changes: its agent works on. It comes back by
  itself when it asks for an approval, and when its tab comes to the front
  (here or from a device). Breaks are kept with the window's tabs across
  restarts, and DroidACP shows and sets the same ones (companion protocol
  19). The room's list also has ✕ beside each person, and a person's menu
  "Close the Tab", which close that tab as its tab's ✕ does (a working
  tab asks first; the only tab has neither), as DroidACP does since
  0.1.139.

## Using it

- **Project folder**: pick it with the folder button in the header. Changing
  it reopens that folder's last chat, or starts a new one. Recent folders are
  remembered.
- **Chats**: **+** starts a new chat; the clock button opens History.
- **While the agent works**: write and send as usual; Stop is a button of its
  own beside Send. Claude takes the message into its turn and reads it before
  its next step; the chat shows it in purple, "You – while it worked", and so
  do phones and tablets. An agent that can't take it then, and a command
  (`/compact`), gets it when the turn ends: it waits in a strip above the
  message box, where it can be taken back to change it, or dropped.
- **Keys**: Enter sends, Shift+Enter adds a new line, Esc stops the agent, and
  `/` lists the agent's commands (Tab or Enter picks one). Ctrl+V attaches a
  copied picture (a screenshot, an image from a browser) or files copied in
  the file manager; text pastes as text. Dropping files on the chat attaches
  them too.
- **Paths in the chat**: click file paths in tool cards and diffs to open
  them in the viewer.
- **Settings** (⋮ menu → Configure…),
  in five areas listed on the left, with a search over all their words:
  - **Agents:** the agent command, extra environment variables, keys, the
    default folder, starting and reopening the last chat, the tour for new
    agents, notes between agents, and extra agent paths
  - **Chat:** showing thinking and animations (all or none), notifications,
    and compacting
  - **Tools:** agent screenshots, and the agent in the terminal
  - **Pixel people:** tab bar, pixel people or both, daily clothes, and
    each agent's look
  - **Phone and tablet:** phone access (with its port), the tablet, and the apps that offered their own tools (look, turn off, Forget)

### Agent tools

The app runs a small MCP server on `127.0.0.1` and hands its address and a
random per-run key to the agent with each chat. Claude sees the tools as
`mcp__plasmallm__screenshot`, `mcp__plasmallm__read_log` and so on. When
the agent asks before using one, the app answers yes itself for the tools
that change nothing (code_map, read_log…) or only what the user sees happen
in the app and can undo there (wake_me, the to-do list, the agent's pixel
person, its test window, a run of the tests), as Kognit does. test_setup is
answered too, as the app then asks you itself; the rest (note_send, restart_app,
the terminal's, extra_paths) are asked as usual, and "Always allow" stops
that. The groups are in `src/agenttoolrules.cpp`. An agent whose
approvals have no "Always allow" (Antigravity's offer only Allow and Deny)
gets the app's own "Always allow … ▾" menu with two scopes: "in this chat"
and "in this project (every chat)" (except `restart_app`, which always
asks). The app answers later requests for the same tool itself. For a
command, the rule covers how it starts ("Always allow git commit …" allows
every later `git commit`), and each part of a chained command needs its own;
a command whose start would promise too much (rm, sudo, git push,
`git commit --amend`, curl, a command substitution or output to a file) is
allowed only as written, and a script written into the command
(`python3 -c`, several lines) gets no "Always allow" at all
(`src/commandstart.*`). The rules are saved in
`~/.local/share/plasmallm/allow-rules.json` so they last across restarts
(unused chat rules are dropped after 30 days). Saved rules can be removed
from the chat's ⋮ menu ("Always allowed here…") or in Settings → Agents.
When such an agent is in its `auto` mode, the app also answers Allow without
asking for `note_send`, the tablet's tools and connected apps' tools, while
still asking for `restart_app`, `terminal_send`, `terminal_preference`,
`extra_paths`, other MCP servers and shell commands. An agent that takes
MCP servers only over stdio, not HTTP (Google Antigravity's `agy acp`), gets
the same tools through `plasmallm-mcp-bridge` (`bridge/`), which the app
names as the agent's stdio server: it passes each message to the app's
server and the answer back, with the key in its environment. It's built and
installed with the app; the window finds it next to its own program.

- **`screenshot`**, target `window`: the Plasma LLM window as you see it.
  Target `desktop`: everything on your screens, optionally after a delay of
  up to 10 seconds. On Wayland this uses Spectacle (or `grim`); elsewhere
  Qt grabs the screens. Set `PLASMALLM_SCREENSHOT_COMMAND` to use another
  tool (`%f` is the file to write, e.g. `grim %f`). Full-size PNGs are kept
  in `~/.cache/plasmallm/screenshots` (the newest 20); the agent gets a copy
  scaled to fit 1568 pixels. Settings → Agent screenshots chooses window and
  desktop, only the window, or off.
  - `size`: `large` (1568 pixels) or `small` (1024 pixels, under half the
    tokens; enough to see the layout, with zoom for details). The default
    is large; "Token frugal" in the settings makes it small, and the agent
    can still ask for large.
  - Desktop captures are silent, so a "Taking a screenshot" notification
    appears first. It closes half a second before the capture, so it isn't
    in the picture. The capture waits at least 1.5 seconds for it.
  - `zoom` (`x`, `y`, `width`, `height` in the scaled picture the agent
    saw) shows part of the last screenshot of that target at full size,
    without taking a new one. On wide multi-monitor desktops, small text
    is only readable this way.
- **`read_log`**: the newest lines of the log (up to 600), optionally only
  ACP messages, the agent's stderr, the app's notes or (`qml`) Qt's and
  QML's warnings and errors, and only lines containing some text. The
  window copies those warnings into every tab's log (binding loops,
  TypeErrors, `console.warn` and `console.error`, with the file and line;
  the same one again within 5 seconds only once; not `console.log`), so an
  agent sees what its QML change caused after a restart.
- **`restart_app`**, for the window run with `scripts/run.sh`:
  runs `cmake --build` on the build folder the window runs from (skip it
  with `rebuild: false`; QML changes need only the restart). If the build
  fails, the agent gets the errors and nothing restarts. Otherwise the
  window restarts when the agent's turn ends, reopens the chat, and sends
  the agent an automatic message so it can carry on, e.g. check its change
  with `screenshot`. Stopping the turn calls the restart off.
- **`todo_add`** (`text`, optional `section`: a heading, matched by its
  start, made at the end if missing) and **`todo_done`** (`contains`: ticks
  the one open item containing that text; when several match, it lists them
  and ticks none). Both answer with the open items. The agent can also edit
  `TASKLIST.md` like any file.
- **`terminal_send`** (`text`; a newline presses Enter, `\u0003` is Ctrl+C)
  types in the Terminal tab, waits for the output (up to `wait_seconds`,
  default 10, less once the command has finished and the output stops), and
  answers with the tab's last `lines` (default 60), its folder and what is
  running. It types in your tab (the one in front, which the panel then
  shows) or its own "Agent" tab, as you chose; before you have, it answers
  that the agent should ask you. `terminal` (`yours`, `own`) overrides that
  for one call, when you asked.
- **`terminal_read`** (`terminal`, `lines`): the same answer without
  typing, e.g. to see an error you got in your terminal.
- **`terminal_preference`** (`choice`: `yours`, `own` or `ask`; `remember`:
  `project` or `everywhere`) saves your answer: per project in the chat
  memory file, or as the setting. Without `choice` it says the current one.
  These three come only where the terminal is built (Linux, macOS).
- **`show`** (`file`, relative to the project or absolute, with `line` and
  `end_line`; or `tab`: `files`, `viewer`, `changes`, `plan`, `todo`,
  `history`, `log`, `terminal`) opens the side panel, even in a narrow
  window where it covers the chat. A file opens in the Viewer, scrolled to
  `line`, with `line` to `end_line` highlighted; a line past the end shows
  the end, and the answer says so. A folder in the project is expanded to
  and highlighted in the Files tab. A missing file, or a folder outside the
  project, is refused.
- **`get_selection`**: the text selected in the Viewer (with its file and
  lines) or in a Terminal tab (with its name and folder), newest first, up
  to 40,000 characters. With nothing selected, it says which file the
  Viewer shows and the line you last clicked there. Text selected in the
  chat isn't included: it is unselected as soon as you click elsewhere.
- **`wake_me`** (`terminal`: `yours` or `own`, when the command running there
  finishes; `file`, when it changes or appears; `notes`, when another agent
  sends it a note; `device`: `connects` or `leaves`; `minutes`, up to a day;
  with several, the first one met; `note`, given back; `cancel`) lets the agent
  end its turn instead of waiting. When it is met, the app sends the agent
  a message marked as sent automatically (with the terminal's last lines);
  during a turn, it waits for that turn's end. One wake at a time: asking
  again replaces it, and opening another chat drops it. A strip above the
  message box shows what the agent waits for, with Wake Now and Cancel.
  Phones see the message like any prompt sent from the computer.
- **`note_send`** (`to`: a tab's name, any case, or `all` for every other
  agent, each getting it as "…, to all agents"; `text`) and **`notes_read`**
  (window only): each tab's agent is named after its project folder (" 2"
  for a second tab on a folder of that name). A note to an idle agent is
  delivered as a message of its own, marked as sent automatically and as
  another agent's words, not yours; to a working one when its turn ends.
  Notes start at most 8 turns in a row for an agent until a person writes
  to it, so two agents can't keep each other going; with "A note wakes an
  idle agent" off, notes wait (a mark on the tab) until the agent reads
  them or waits for them with `wake_me`. `notes_read` lists the agents
  (folder, working or idle), the notes waiting, and whether the agent's own
  latest notes arrived. The chat leaves delivered notes out, and a turn a
  note started neither notifies you nor marks its tab as finished; with
  "Show the agents' notes in the chat" on, a note shows as "A note from …"
  with its words. The app's log notes who wrote to whom, not what. Notes are kept for a week in
  `agent-notes.json` in the app's data folder, readable only by you.
- **`devices`**: phone access's state, each device connected (its app and
  version, companion protocol, since when, the chat it shows) and the last
  five to leave, with why.
- **`extra_paths`**: lists, adds to or takes from Settings → "Extra agent
  paths", the folders (or files) outside the project where agents keep
  things, separated by `;` (`~/…`, absolute, or relative to the project
  folder). A picture an agent names in a reply reaches phones and tablets
  from the project folder, the app's cache, `~/Downloads/TabDeskAgent` and
  these, so an agent that saves generated pictures elsewhere adds its
  folder. Antigravity's (`~/.gemini/antigravity-cli/brain`) is there from
  the start. Every tab's agent shares the list.
- **`chat_search`** (`text`; `who`: `user` or `agent`; `limit`, 1 to 30,
  default 8): the chat's messages with every word given (any case), newest
  first, as excerpts with their number in the chat and, for Claude, when
  they were said. For Claude it reads Claude Code's own transcript
  (`~/.claude/projects/…/<chat>.jsonl`), which has the whole chat across
  compactions, leaving out the summaries and subagents' chats; for other
  agents, what Plasma LLM recorded of the chat. The running turn is left
  out, as the agent has it (its prompt may have the very words).
  With `chats: "project"`, every Claude transcript of the project's folder
  and its git worktrees (also those whose folder is gone), newest message
  first, as shorter excerpts naming the chat (its first prompt) with a
  `ref`; `ref` alone gives that whole message. A project's transcripts can
  be gigabytes, so it runs off the main thread, maps the files instead of
  reading them line by line, keeps only the newest matches (counting the
  rest), and stops once the older chats can't hold newer ones, as no
  message is newer than its file: here 0.2 s for 290 MB, for 2.5 GB 0.3 to
  0.9 s for a common word and 1.5 s for a rare one.
- **`journal_write`** (`text`, under 4,000 characters): an entry in the
  project's journal (see the tools above), with the tab, agent, chat and
  time as its heading (`## 14:32 · tab plasmaLLM · Claude · chat <id>`)
  in that day's Markdown file, which the user can read and edit. It clears
  the entry a warning asked for. With `pin: true`, the text (under 1,200
  characters) is pinned instead, ticked, with the next number; the same
  text again, or one past the ticked notes' ceiling, is refused. `unpin`
  (a note's number) unticks one: kept, not sent; only the user removes
  notes. The chat says when an agent pins or unticks one. **`journal_read`** (`text`, optional;
  `projects`: `this` or `all`; `limit`, 1 to 20, default 5): the newest
  entries, or those with every word (any case), whole, newest first; off
  the main thread. Without `text`, in this project, it starts with the
  ticked pinned notes and their numbers.
- **`compact_after_turn`** (`instructions`, optional): the chat is
  compacted when the agent's turn ends, e.g. after it finished a piece of
  work, with its instructions or else yours from Settings; a Stop drops it.
  An agent without `/compact` is told it can't. With `then` (what it'll
  carry on with), the app sends that back to the agent once the compaction
  is done, so it goes on without you having to write; if you write first,
  it goes with your message instead. With `model` (and
  `effort`, `why`), it suggests going on with another model after
  compacting, when what's next fits one better (a cheaper one for routine
  work, a stronger one for hard work): a card in the chat asks you to
  compact now and switch, switch at the next compaction, or keep the one
  running. Nothing changes until you pick. The switch is made when the turn
  with the compaction ends, before the next message, which tells the agent:
  a compaction starts the prompt cache over anyway, so switching then costs
  only the summary, while switching in the middle of a long chat reads all
  of it again at full price. The pick isn't kept for later chats, as one in
  the model menu is. While the suggestion waits, a strip above the message
  box repeats it with the same buttons (one line with Cancel once you chose
  the next compaction), so it can't scroll out of view; it survives a
  restart of the app. A phone or tablet shows the same card and can answer
  it (companion protocol 30); nothing waits for one.
- **`code_map`** (`name`, `file`, or `unused: true` with `under`, a folder;
  nothing for an overview): a map of the project's code, read-only. `name`
  says where a function, type or class is defined (`Owner.name` for a
  method) and who uses it, by file and line and the function each use is
  in; `file` gives what a file defines, with line numbers and how used each
  thing is (250 rows at a time; `lines: "1200-2400"` for a part), and the
  files it uses and that use it; `unused` lists
  suspects, definitions nothing else names, and the files nothing imports.
  It matches names, with no compiler: definitions are found by how a line
  starts, in 18 languages (QML too), and JavaScript, TypeScript and Python
  imports tie files together. A QML file is a type named after the file;
  its ids stay in the file; `onX:` handlers count as uses of a signal `x`
  (`onXChanged:` of a property); a script QML imports as `Utils` is called
  as `Utils.f()`. The map is built in the background (a third of a second
  for this project) and kept until a file changes. Ported from Kognit; see
  `docs/code-map.md`.
- **`go_to_definition`** and **`find_references`** (`path`, `line`, and the
  `name` on that line or its `column`): where something is defined, and
  every place that uses it, as `path:line:column` and the line, asked of a
  language server (`src/lsp/`, `docs/lsp-tools.md`): clangd for C and C++,
  rust-analyzer, qmlls, and Godot's editor for GDScript. One set of servers
  per project folder, shared by its tabs, started on the first question and
  stopped after 10 minutes unused or when the app quits; they hear of the
  agent's edits as they happen, and of files its commands changed when its
  turn ends. A file no server serves (or whose server isn't installed, or
  isn't switched on yet) is answered by `code_map` by name, saying so. A
  server still reading the project answers "ask again in a minute", which
  isn't an error. Read-only, so the app approves them itself. The tools are
  offered only when a server can answer and the chat's project has files
  in its language (and, for rust-analyzer, a Cargo.toml). All four are
  switched on (tried with the app 2026-11-30). Godot's editor answers
  when it has the chat's project open; otherwise, when Godot 4 is
  installed, the app starts a Godot of its own without its editor (in
  `~/.local/share/plasmallm/godot/`), which runs the project's `@tool`
  scripts and plugins as rust-analyzer runs build scripts; the Godot
  switch turns both off. Godot's references also list the name in
  comments, and say so.
  This repository's build writes `build/compile_commands.json` for clangd,
  whose index goes in `.cache/` (ignored). A server that stops or
  crashes is noted in the log, with the last it wrote to stderr.
  Settings → Tools → "Language servers" chooses how much of the processor
  clangd and rust-analyzer may use as they read a project: half (the
  default) or all but one core; a change starts the running servers
  again. Its check boxes switch each server on or off (`lspServersOff`,
  all on by default): one switched off stops in every folder, and its
  language gets `code_map`'s answer, saying so. On a computer with less
  than 8 GB of memory the servers are set up to use less (clangd at most
  2 threads and 4 open files, rust-analyzer without macros and build
  scripts, one of the two running at a time; `docs/lsp-tools.md`).
- **`find_implementations`** (the same arguments): what implements or
  overrides the thing named on that line, as "2 implementations in 2
  files:" and a `path:line:column` row each: a class's subclasses and a
  virtual method's overrides from clangd, a trait's impls and a trait
  method's implementations from rust-analyzer. Offered only when one of
  those two can answer here. For a file whose server doesn't answer it
  (qmlls and Godot's don't), or with none, `code_map` answers by name with
  what extends the type ("Extended by", e.g. a GDScript `extends`, a QML
  file built on it) or overrides the method, saying so. Read-only.
- **`blast_radius`** (`since`: `"turn"`, the default, `"chat"`, or a git
  commit such as `"HEAD"`): what the code changes since then may have
  broken, read-only (`src/blast/`, `docs/blast-radius.md`): a function or
  type removed or renamed whose name is still used, a call that no longer
  fits a function's parameters, and a deleted file still imported or
  included, as `file > name > line - reason (how)`. It compares the code map
  from then with the one now, so commands' edits and the user's count too.
  The app also checks by itself when a turn that changed code ends (not a
  stopped one, a `/compact` or the tour): the chat shows "No issues found
  for blast radius", or a card with what it found; nothing after a turn
  that changed no code. The card's places open the file at that line, and
  its "Not a problem" (with Undo) is kept for the project
  (`plasmallm/blast-not-a-problem.json` in the data folder, beside
  `chats.json`): that finding isn't shown, told or given by the tool again.
  With Settings → Tools → "After each turn" on its default, the agent
  hears what was found as a message from Plasma LLM, at most once per
  message from you and each problem once in a chat, folded to a line under
  the card; "tell only me" only shows it, and "Don't check" turns it off.
  A language server already running confirms or clears what it can; none
  is started for it. Devices on companion protocol 24 get the card
  (`_plasmallm/blast`, with each place's lines of code), live and in the
  chat's history, and their "Not a problem" counts as the window's
  (`src/phoneblast.cpp`, docs/companion-protocol.md).
- **`run_tests`** (`only`: names of tests, `last`: the last result again,
  `since`: a commit to compare the failures with, `stop`, `worktree`) and
  **`test_setup`** (`command`, `only_arguments` with `{names}` where the names
  go, `build`, `prepare` and `prepare_when` for `since`'s copy of a commit,
  `folder`, `results`, `junit_folder`, `watch`, `show`, `timeout`, `remove`): the project's tests, run without a shell and
  read by `src/testrun/` (`docs/run-tests.md`). The app asks you itself
  before a new or changed command is set up, whatever the agent's mode and
  whatever it's always allowed; a change of how the output is read asks
  nothing. The commands are kept in `plasmallm/test-setups.json` in the data
  folder, never read from the project, one for a repository and all its
  worktrees. The answer has the failures first, compared with that folder's
  last run (`~/.cache/plasmallm/tests/`, with the whole output of its last
  10 runs), and the files changed since then or edited while the tests ran.
  A run of over 20 seconds answers "still running", and its result goes into
  the agent's turn, or starts one (before a `wake_me`, which stays). Whole
  runs go one at a time across the tabs, and one folder has one run at a
  time; named tests start at once. Stopping the agent's turn ends a run
  started in it, and so does opening another chat in the tab. `notes_read`
  says whose tests run, and `restart_app` doesn't restart over them unless
  told to (`end_tests`).
- **Worktrees** (`src/git/`, `src/workplaces.*`, `docs/worktrees.md`):
  `code_map`, `blast_radius` and the language server tools read one folder,
  and follow the agent into a git worktree of the project.
  - **Where it works:** the app notes each file the agent edits and the
    folder each of its commands starts in (`cd DIR && …`).
  - **Which folder a tool reads:** the worktree the agent last worked in,
    else the project's folder. Their `worktree` argument (a folder or a
    branch) picks another, and an answer from a worktree says which on its
    first line. Only the project's own worktrees are read, never another
    folder.
  - **Not found:** a name `code_map` doesn't find names the other
    worktrees.
  - **Editing elsewhere:** after an edit in another repository, the answers
    say the agent has been editing outside the project.
  - **blast_radius:** each turn checks the worktree it started in against
    that worktree's map from the turn's start. Every other worktree the
    turn worked in is checked against its last commit, and says so. The
    tool also says what it checked.
  - **At the chat's start**, a project with worktrees lists them for the
    agent.
- **`app_status`** (window run from a build): the running app's version
  and build number, start and build times; the source folder's commits
  since the one it was built from, and uncommitted files; and the files changed since the start, as what a
  restart picks up (QML and JavaScript) and what needs a rebuild first (C++).
- **The test window** (`ui_start`, `ui_stop`, `ui_screen`, `ui_get_item`,
  `ui_tap`, `ui_type`, `ui_scroll`, `ui_key`, `ui_wait_for`), only for a
  chat in Plasma LLM's own source folder, in the window run from a build:
  the agent starts a second Plasma LLM of its own to try its UI changes on
  and check them by using them, instead of only looking at screenshots of
  yours. It's the current build (`plasmallm-preview --agent-tools SOCKET`)
  with the QML from the source folder, offscreen (`visible` also shows it
  on your desktop), always with the mock agent (`tests/mock_agent.py`),
  never a real one, in a throwaway home with its own settings, chats and
  small sample projects; phone access stays off. `ui_start` takes `size`,
  `tabs` (1 to 3), `settings` and `qml`, another QML file to load as the
  window, e.g. a redesign tried without touching yours. Its items are what
  a screen reader sees (Qt's accessibility tree, plus plain Text and the
  parts that scroll), in the shapes of TabDesk's tablet tools: ids by place
  (`0.10.2`) checked against what was read, roles (`button`, `text`,
  `text_field`, `tab`, …), labels, values and states, text over 100
  characters cut, at most 400 items a read; locators `{id}` or
  `{content_contains, role}`, which must match exactly one item (of
  several, the one whose text is exactly that); the same errors
  (`not_found`, `ambiguous`, `stale`, `outside`, `focus`, …). Taps and keys
  are the window's own mouse and key events (QtTest's), typing is the text
  input's. `ui_get_item` also says the item's QML type and the file it is
  declared in. Each answer ends with any new QML warnings from the test
  window, and screenshots are saved like the `screenshot` tool's. It closes
  after 20 minutes unused, and when its tab closes or the app quits.

### Other ACP agents

Any agent that speaks ACP over stdio works. Put its command line under
Settings → Command and check that agent's docs for its ACP flag or adapter.
It gets the app's tools over HTTP MCP when it takes that, else through
`plasmallm-mcp-bridge` (see Agent tools).
History needs an agent that can list and load sessions (`session/list`,
`session/load`); with other agents it says so and every chat starts new.
Claude's adapter from 0.115 on replays a chat's whole history when it loads
one, which can take minutes for a long chat. With those versions the app
opens the chat with `session/resume` (nothing replayed) and shows it from
Claude's own transcript, from the last compaction on, with a line saying
that earlier messages aren't shown.

### Security and privacy notes

- The agent runs as your user, in the chosen folder, with your permissions,
  just as when you run it in a terminal.
- Claude's adapter reads and edits files itself, like Claude Code does. The
  app also answers ACP file requests (`fs/read_text_file`,
  `fs/write_text_file`) for agents that use them. Either way, asking for
  permission is up to the agent and its mode: Claude asks before edits and
  commands unless you choose "always allow" or a permissive mode. The
  Changes tab is built from the edits the agent reports.
- Chats are stored by the agent (Claude: `~/.claude/projects/`). The app
  only keeps each folder's last chat id and bookmarks, in
  `~/.local/share/plasmallm/chats.json`. To show your last prompt in History
  it reads the end of Claude's transcript files; it never writes them.
- Screenshots the agent takes go to its model like your messages do. The
  agent asks first unless you allowed the tool for good; Settings → Agent
  screenshots limits it to the window, or turns it off. The tool server
  only listens on `127.0.0.1`, needs the per-run key, and refuses requests
  from web pages.
- Phone access is off until you turn it on. It listens only on this
  computer's Tailscale address (port 8766 by default), never on Wi-Fi or
  other networks. It lets in only devices that Tailscale says belong to the
  same account as this computer. Devices shared into your tailnet, tagged
  devices and other accounts are refused and logged. A connected device can
  do what you can do in the window: send prompts, approve edits and
  commands, open chats and folders, and list folder names.
- API keys go under Settings → Keys, each for one agent (Codex's
  `OPENAI_API_KEY`, say) or for every agent. They are kept apart from the
  settings in `~/.config/plasmallm/keys.json`, readable only by you, and
  given to that agent as environment variables when it starts; Settings
  lists their names, never the values. The "Environment" field, by
  contrast, goes to every agent and sits in plain text in the settings file
  (`~/.config/plasmallm/plasmallm-preview.conf`). For Claude, prefer your Claude Code
  login.

## Development

```sh
cmake -B build && cmake --build build -j"$(nproc --ignore=2)"

# The UI in a window against a scripted fake agent (no account, no API calls):
build/bin/plasmallm-preview --cwd /tmp/demo --command "python3 $PWD/tests/mock_agent.py"
```

Each build has a number, `b<commits> <short hash>` (e.g. `b111 c1cfde0`),
with `+` after the number when built from uncommitted changes (untracked
files included) and `dev` without git: the commit count, so every build of
the same code gets the same number, though it rises only along one line of
history. `cmake/BuildNumber.cmake` makes it on every build into
`build/generated/plasmallm-build.h`, rewritten only when it changes, never
into the source tree (as a large Godot project does it, TASKLIST item 54).
The version comes with it: `project()`'s major and minor version in
`CMakeLists.txt` and the same commit count, so `0.2.111` goes with
`b111`, and each commit raises it (`project()`'s own `0.2.0` without git).
Raise the minor version by hand for a bigger step. Both show
under Settings' pages, in `plasmallm-preview --version`, `app_status`, the
message after `restart_app` and a diagnostic log's summary. The QML is read
from the source folder at start, so the number describes the C++;
`app_status` says when the QML changed since.

The preview loads the QML straight from `package/contents/ui`, so restarting
it picks up QML changes. The scripted options are for headless smoke tests:
`--prompt`, `--attach`, `--auto-approve`, `--screenshot`, `--side-tab`,
`--open-file`, `--qml` and `--verbose` (prints session events). Use
`--config` with a scratch file so tests don't touch your settings.
`tests/headless.sh` does all that for you: it runs the preview offscreen
against the mock agent in a throwaway home (its own settings, chats and
caches), with a small sample project and `tests/fake_screenshot.sh` standing
in for Spectacle, and passes its arguments on, e.g.
`tests/headless.sh --prompt hello --screenshot "$PWD/shot.png"`.

The mock agent (`tests/mock_agent.py`) streams text, thoughts and a plan, reads
a file, asks to edit one, and runs a "command". Like Claude it edits files
itself; `--client-fs` makes it use the client's `fs/*` methods instead. Its
chats are saved to `$MOCK_ACP_STORE` (default: a file in the temp folder), so
History, reopening and replay can be tested across runs. `MOCK_MODE=acceptEdits`
(or another mode id) sets the starting mode, `MOCK_COMMAND_SECONDS` how
long the command takes, and `MOCK_REPLAY_DELAY` the pause between replayed
messages (0 to measure how fast the app opens a chat). A prompt line like `tool screenshot {"target": "window"}`
makes it call that tool on the app's MCP server, as Claude would;
`MOCK_MCP_SELFTEST=1` also checks that the server refuses requests without
the key, from browsers, and to other paths (the results are in its stderr,
which `tool read_log {"source": "stderr"}` brings into the chat).
`MOCK_SYSTEM_PROMPT_FILE` makes it save the system prompt the app sends.
`--no-http-mcp` and `--no-system-prompt` make it an agent like Antigravity:
its MCP servers over stdio only (so through `plasmallm-mcp-bridge`), and the
app's instructions with a chat's first message.
A line like `progress {"title": "Demo", "steps": ["A", "B"], "done": 1}`
makes it call a progress tool, as an agent with the `godot-progress` mod
would.

`tests/lsp_tools_test.py` tests `go_to_definition`, `find_references` and
`find_implementations` headless, with the mock agent and `src/lsp/tests/fake_lsp.py` standing in
for rust-analyzer (the `PLASMALLM_LSP_CLANGD`, `_RUST_ANALYZER`, `_QMLLS`
and `_GODOT_PORT` variables point a server at a command, or a port for
Godot, and empty means not installed), in three windows side by side: the
answers, as an error when the name isn't on its line, and `code_map`'s for
a file no server serves, whose server isn't installed, or whose Godot
editor has another project open; an edit through the app and a file a command wrote reaching the
server; `find_implementations` answering what implements a trait, that
nothing implements a function, and with `code_map`'s "Extended by" for a
GDScript class; a crash in the answer and the log; "still reading", no error,
after src/lsp's 45 seconds; and nothing left running. The mock agent's
`fswrite PATH TEXT` writes a file through the app, and `touch PATH TEXT`
straight to the disk, as a command would. `build/bin/lsp_test` (from
`src/lsp/tests`, run by `run_all.py` as `lsp`) tests `src/lsp` itself
(from Kognit), without the app.

`tests/blast_test.py` tests `blast_radius` in the app, headless, with the
mock agent on a small Python project in git, in four windows (one per
setting, and one whose README names the function a turn renames: the card
lists the README after the code, and the agent's message asks it to update
the doc): nothing after a turn that changed no code, "No issues found"
after one that broke nothing, the agent's message from Plasma LLM after a
rename that left a call behind, the tool since the turn, the chat and HEAD
(and a bad commit name refused), a break repeated after a fix shown on
the card but not told again, and "Not a problem": marked on both cards,
kept for the project, then left out of the next check and the tool's
answer; with "me" it's only shown, and Undo leaves nothing kept; with "off"
nothing. The
mock agent's `wait SECONDS` pauses, so the app has read the map a turn
starts with. `build/bin/blast_test` and `build/bin/blast_lsp_test` (from
`src/blast/tests`, run by `run_all.py` as `blast_check` and `blast_lsp`)
test the check itself (from Kognit), without the app.

`tests/run_tests_test.py` tests `run_tests` and `test_setup` in the app,
headless, with the mock agent in two tabs and a small script as each
project's test runner: the app asking for the command itself, your No and
Yes, a changed command asking again; new, repeated and fixed failures,
skipped ones, named runs, the last result again; a slow run's result in a
turn of its own and into a running one, with a `wake_me` left alone; the
other tab waiting its turn; the card's Stop, the agent's, a stopped turn and
another chat opened; and Settings' list. `build/bin/testrun_test` (from
`src/testrun/tests`, run by `run_all.py` as `testrun`) tests the running and
the reading of each runner's output (from Kognit), without the app.

`tests/since_test.py` tests "did I break it?" in the same way: failing tests
run a second time, then in a copy of the commit, and each verdict on the
card; an older commit, files edited in between, a Stop on the way; the
prepare command run only in the copy and only when needed; a repository in a
subfolder (`folder`) and its worktree; and the copy going with its command,
or after four weeks unused.

`tests/blast_phone_test.py` tests the card on devices (protocol 24), with
stand-in phones: the card after the turn and before the message to the
agent, with the lines around each place and no computer paths, and none for
a device on 23; "Not a problem" from a device, refused without a key or for
another chat, told to every device on the chat and kept; the card in a later
device's history at its place, as marked now, and with the earlier page when
it asked for the last messages only; then Undo.

`build/bin/commandstart_test` (from `src/tests`, run by `run_all.py` as
`commandstart`) tests which commands an "Always allow" can cover by how they
start, which only as written, and which not at all, without the app.

`build/bin/codemap_test` (from `src/codemap/tests`, run by `run_all.py` as
`codemap`) tests the code map without the app: every test of Kognit's
outline, imports, called-for-you and map, ported with the same inputs and
answers, and the parts that aren't Kognit's (QML, destructors). Give part
of a test's name to run only some. `src/codemap` also builds on its own, in
seconds (its CMakeLists.txt says how).

`tests/markdown_test.qml` checks chat text as Qt's Markdown renders it, e.g.
that a stray `<tag>` doesn't swallow the rest of a message:
`QT_FORCE_STDERR_LOGGING=1 QT_QPA_PLATFORM=offscreen /usr/lib/qt6/bin/qml tests/markdown_test.qml`
(without the first variable it prints nothing).

`tests/phone_test.py` tests phone access headless. It starts the preview
offscreen with the mock agent and `tests/fake_tailscale.py` standing in for
`tailscale` (`PLASMALLM_TAILSCALE_COMMAND`). Then small WebSocket "phones"
connect from loopback addresses that the fake knows as your devices or
someone else's. They join, prompt, approve, switch chats and folders, and
check the refusals (a chat that's gone among them) and who started a turn,
the agent's `devices` tool and `wake_me` on a device leaving, and a tool's
pictures that an agent sent only in `rawOutput` (as Codex does) reaching
the phones in the tool's content, pictures only pointed to on the laptop
(a tool's link, SendUserFile, a file a reply names) reaching them as
pictures (and from the extra agent paths, which the agent adds to with
`extra_paths` and the window saves), a project's to-do list read from a phone, with word when it
changes, and files saved from a phone (refused outside a chat's folder,
into hidden ones, through a link or over a file), files sent to a phone
and a folder's list (whole or in parts, with the same refusals, links into
hidden folders among them), the journal read, and a new chat's folder made
only inside the home folder.

`tests/copy_test.py` tests right-click → Copy in the real window: it
right-clicks a message, a selection, a link, a code block, a command, its
output, a diff and a file in the Viewer, picks from each menu with the
mouse, and reads the clipboard; then it closes the only file open, and one
of two, with the Viewer's ✕ (screenshots `copy-menu.png` and
`copy-viewer.png`).

`tests/skill_texts_test.py` tests the line about skill texts after a
compaction in the real window, with transcripts written as Claude Code
writes them: nothing under 10k tokens; then a line naming the skills, the
biggest first (a subagent's left out); not again for the same ones, but
again when they grow by 10k; its link starts a new chat, and is off while
the agent works (screenshot `skill-texts.png`).

`tests/history_test.py` tests shorter histories for phones on long saved
chats of the mock: a device that doesn't ask gets the whole history as
before; one asking for the last 10 messages gets whole turns, after the
latest title, mode, commands, plan and context bar from before them; earlier
pages come marked until the first message; bad cursors are refused; "all"
comes with its total; a page stops at about 4 MB; and in a 40 MB chat a
ping's pong comes early, not behind the history.

`tests/resume_test.py` tests opening a chat with `session/resume`: the mock
replays nothing, and the messages, thinking and tool calls come from a
transcript, from its last compaction on; without one the chat opens empty but
works. It also checks that a new chat asks for Manual, as before adapter
0.119, unless Claude's settings name a starting mode.

`tests/tablet_test.py` tests the tablet tools the same way: a fake tablet
companion offers its tools and answers `mcp/message` as DroidACP would, and
the mock agent calls them (prompt lines like `tablet screen {}`). It covers
calls passed through, refusals and errors, timeouts, Stop, one call at a
time, approvals asked elsewhere (Claude's, and another agent's known only
by its tool's name: `tablet~` lines ask as Antigravity does, with the app's
"Always allow in this chat"), the acting tools (a tap's approval holding
a read, wait_for's own timeout, acting_off), the cap of 30, tablets disconnecting
or replacing each other, and who is calling. A second run with two tabs
checks that a call from the tab in the back is that tab's, that
switching tabs doesn't stop it, and that a device can stop that tab's turn.
A third run tests the shared folder against a fake TabDesk folder: copies
both ways in chunks, the SHA-256 checks and retries, never replacing a file,
the approval's title, progress, Stop mid-copy, refusals, and an older
DroidACP being turned away. The strip above the message box is screenshotted
while a call runs and in the next turn, and the file cards at the end, and kept in a
`/tmp/plasmallm-tablet-shots-*` folder for a look.

`tests/apps_test.py` tests an app's own tools (companion protocol 34) with
a fake app on a fake phone, which answers Plasma LLM's `initialize` and
`tools/list`, then the agent's calls (prompt lines like
`app characters roll {}`): the read, with the chat being opened waiting
for it; what is kept of the app's tools and what's left out; calls with
their chat, folder and caller; answers and errors passed on; calls side by
side; a time limit per tool; Stop; a changed tool list; declarations
refused; a failed read retried; another connection taking the app over;
and the app leaving. A second run, after a restart, drives the window:
the remembered tools in a chat started before the app is back, Settings'
list (screenshot `apps-settings.png` in a `/tmp/plasmallm-apps-shots-*`
folder), turning the app off, and Forget.

`tests/agents_test.py` tests tabs with other agents from a phone (companion
protocol 15), with the mock agent as both Claude and "Mock Codex" (an agent
of the user's own) and a small registry of its own, so nothing is fetched:
the agent list and its order, agents that can't start, a new tab with
another agent and talking to it, the keys of Settings → Keys reaching each
agent (its own and those for every agent, not another's), showing and
closing tabs (a working one
only with `force`), `/msg` and `/all` from the phone (protocol 29: the
tabs' names, the commands it's offered, who got it, the mark on the
message, a name that is no tab's), an agent that exits at once, and the tab and its chat
coming back after a restart. A screenshot of the tab bar is kept in a
`/tmp/plasmallm-agents-shots-*` folder.

`tests/welcome_test.py` tests the tour for new agents: in a new folder it
comes after the chat's first turn (with what it should mention), the agent
answers, another agent in the same folder gets its own, an agent without
HTTP MCP (the mock's `--no-http-mcp`, like Antigravity) gets the tools
through `plasmallm-mcp-bridge` and adds a to-do item with them, a restart sends
none, and with the setting off none comes; and in the window's chat it is
one line that opens on a click (screenshots `tour-closed.png` and
`tour-open.png`). An offscreen window sends no tour unless
`PLASMALLM_WELCOME=1`, so the other tests don't meet it.

`tests/compact_test.py` tests compacting earlier: no compaction below the
point; past it, `/compact` with the instructions as a turn by the app that
devices see without a message; once until the context drops below again;
none after Claude compacts by itself, after a Stop, with the setting off or
for an agent without `/compact`; a plain `/compact` for one that takes no
input; `compact_after_turn`, `chat_search` (from the app's record, and
from a Claude transcript, without its summaries; over the project's chats,
with a ref for a whole message, the newest kept, stopping before older
chats that can't change the answer) and `code_map`; the last chat's recap
(how the last one here ended), with a new chat's first message only; the cards' words, the
cost kept when a usage update has none, the plan's use, and the point the
header shows (Plasma LLM's, or Claude's own from a `settings.json`); after
a restart, a replay without Claude's summaries. In the window's chat, a
reopened compacted chat and the header (screenshot `compact-chat.png`).

`tests/switch_test.py` tests switching the model and effort at a
compaction (TASKLIST item 68), in a window driven by a harness that presses
the card's buttons: the agent's suggestion on a card, with nothing changed
until a pick; "Compact now and switch" (the app's `/compact`, then the
model, then the effort); "Switch at the next compaction" (after the turn the
agent compacted in by itself, to an effort only the new model has); "Keep";
a model the menu lacks refused; the agent told of each switch with its next
message (screenshots `switch-card.png`, `switch-waiting.png`); the strip
above the message box, and its Later; a suggestion kept across restarts
(asking, then waiting, then done after the next compaction). And for
devices (protocol 30), with a stand-in phone: the card on every change of
state, a device's answers (`not_pending`, `invalid_params`,
`not_open_chat`), a newer suggestion replacing a waiting one, the cards in
the history of a device that joins later in their latest state, and nothing
for a device on 29.

`tests/usage_test.py` tests the agent's own usage, in two windows: an
agent that takes messages into its turn (as Claude) is told past 80% in
the middle of a turn, once, and again after a compaction; `context_check`
and `week_check` answer; the plan past 80% at a turn's end goes with the
next message, in a reminder block, and the chat notes it; an agent that
can't be steered gets it with its next message, with no turn of the app's
for it but the journal's reminder after the turn that took it. The mock's
`plan SESSION WEEK` sets the plan's use it reports.

`tests/tokens_test.py` tests the token log: the mock's
`tokens READ COMMAND PICTURES COST` turns report real counts by model and a
running cost, with a Read (its result sent twice, counted once), a
subagent's search (kept apart), a command's output in two parts and
pictures. compact_after_turn's compaction is marked on its line, the next
turn's says it paid for it, and
`context_check` adds up the chat, the tools since the compaction and RTK's
day (`tests/fake_rtk.py`, through `PLASMALLM_RTK_COMMAND`). A second window
reopens the chat with the running total brought back
(`MOCK_TOKENS_COST_START`): its first turn has only that total, the next its
own cost again. Both windows switch off the adapter's own idle compaction
(`MOCK_SESSION_META_LOG` records the `_meta` a chat starts with).

`tests/journal_test.py` tests the project journal: `journal_write` files
an entry with the tab, chat and time in the day's file, private details
taken out; `journal_read` (newest, by words, every project's); the 80%
warning asks for `journal_write`, a turn without an entry gets one
reminder, not two, before the app's own compaction and after a message
typed during the turn; an entry clears it; a compacted chat gets its
entries since its last compaction back (the newest 3 of 4, oldest first;
just the newest when there are none), into the running turn when Claude
compacted by itself; a new chat gets its tab's last 3, and after its own
compaction only what's new; a device's new chat asking
for 2 of them (`journalEntries`) gets 2, then and after its compaction,
and the chat says a device started it; a new chat in a git
worktree starts with the journal's newest entry, from another tab (one
journal per repository, by its first commit, kept when renamed); an
agent toured before the journal is told of it once; the computer's user
name and git's `user.name` (made-up ones, the global and the repository's
own, whole and word by word, an everyday word only as a name) are taken
out; a journal begun before a repository's first commit carries on
after it, renamed by the commit; in a project with no journal the agent
is asked once for the first entry (the folder made with it, recording
the project's folder in `folders.txt`; every known project's journal
records its folder at the start too); after the history is rewritten (a
new first commit, the old one kept), the journal is found by that
record; and a different project made in the same folder starts its own,
the other journal kept as it was.

`tests/prompt_cache_test.py` tests the prompt cache: from a transcript
written as Claude Code writes it, the meter under the pixel person
(3 blocks at 30 minutes, 1 at 8, iced over when cold and after a
compaction, 6 after the next request), an hour's or five minutes' TTL, a subagent's
requests left out; a 150k chat idle until four minutes before cold is
compacted with the user's instructions, once, as a turn of the app's;
not while the agent waits with `wake_me` for a file or for a time before
the cache goes cold, but compacted when it waits longer or for a device,
and still woken after; not a 50k one, a five-minute
cache, or one already cold, also when the app is held up until then; after
a sleep that ends in time (a preloaded library, `tests/clock_shift.c`,
moves the app's clock on but not its timers) it's still compacted; and that phones get the cache in the tab's
state (protocol 26), cold after a compaction (27), and the plan's use,
session and week with their reset times (28).

`tests/tabs_test.py` tests the window's tabs headless, through a harness
that drives the real window three times: two saved tabs come back, each
with its own agent and chat; a phone (as in `phone_test.py`) follows the
tab in front (an older device, protocol 1), dropping the approval it was
asked when another tab comes to the front; the marks, History bringing a chat open in another tab to the
front, a second tab on a folder, closing tabs; `restart_app` waiting for
the other tab, then the window after the restart; a normal start while
another Claude has a tab's chat; and a restart from a window without saved
tabs, which must open the chat once. It also covers the break room: a
tab's person there and back, from the window and from the phone, coming
back for an approval or when its tab comes to the front, and kept across
the restart; and closing a tab from the room's ✕ and from a person's
"Close the Tab" (asking first when its agent works), which the only tab
doesn't offer. Two tabs are saved as a screenshot.

`tests/own_tab_test.py` tests companion protocol 25, each device following
its own tab, through the same kind of harness: a phone and a tablet on 25
on different tabs, which a laptop switch doesn't move (a device on 24
follows it); a tablet action's approval in a tab the tablet doesn't show
(the phone there answers, the tablet hears it waits); the tablet hearing a
person's message in a chat it doesn't show, from the phone or the laptop;
a new chat and a chat no tab has, in the device's own tab when it's free,
otherwise in a new tab in the back; a new chat with `sameTab` (protocol
32) in the device's own tab though it's in front on the laptop (not while
another device follows it), dropping the last chat's title; the marks for a device following a
tab (a phone icon with a green dot on its tab and on its person, for a
phone and a tablet alike, naming it), and no green
dot for a turn a device following the tab saw end; "Pixel people only"
(no tab bar, names under the people, a "+", the restart in More); and the
laptop closing a tab a device follows. The window is saved as screenshots.

`tests/remote_test.py` tests Remote Control headless, with the mock agent
answering `/remote-control` as `claude-agent-acp` does (`MOCK_REMOTE_CONTROL=1`)
and playing turns "from the Claude app". It covers the switch and its link,
the notice it shows instead of the agent's answer (a row of its own, and
for phones the answer under an id of its own), typing the command, turns from the app and Claude's own (working, then
done, with a phone following), messages from the app marked as such (also
in a reopened chat, saved as a screenshot), Stop, a turn whose end never comes, a
message from the app during your own turn, and Remote Control coming back
after `restart_app` (after the restart notice), or being tried once when
it can't be turned on.

`tests/elsewhere_test.py` tests the laptop's side of "one Claude per chat"
headless, with a fake `~/.claude/sessions` (`CLAUDE_CONFIG_DIR`) and a
sleeping process standing in for the other Claude: the start-up reopen, and
History's question (saved as a screenshot), down to closing the other one.
The phone's side is a section of `tests/phone_test.py`.

`tests/terminal_test.py` tests the Terminal tab and the terminal tools
headless (with bash as the shell): asking first, typing in your tab and in
the agent's own, waiting for a command to finish, and saving the choice.

`tests/wake_test.py` tests `wake_me` headless: the refusals, replacing and
cancelling, and being woken by a command in a terminal tab, by a file
appearing during a turn (the message waits for the turn's end), and by
time.

`tests/show_test.py` tests `show` and `get_selection` headless: files at a
range of lines, a line past the end, folders, tabs, the refusals, the side
panel opening, and `get_selection` with nothing selected (the mock agent
can't select text; try that in the app).

`tests/journal_view_test.py` tests the Journal tab headless with journal
files written beforehand: entries by day, newest first (of one minute, the
later first); a search; every project's; an entry appended on disk shows by
itself; what a click asks for (the day's file at the entry's line); a page
at a time with "Show more"; entries as Markdown (a heading as a bold line,
raw HTML escaped, lists indented less, a long one cut between two lines);
a drag on an entry's text selects it and a click opens it; an older day's
file edited in place is read again; a search with no match.

`tests/todo_test.py` tests the To do tab's list and its animations
headless: hiding and showing the done items, ticking with Hide done on, the
rows after each step, that removed rows slide away (Qt stops doing that when
the list is reset or changes size at that moment), that a row growing while
rows fade in doesn't end up drawn over the rows below it, and animations off.

`tests/chat_motion_test.py` tests the chat's animations headless with the
mock agent: new rows (your message, the reply, tool and permission cards)
ease in once, while a reopened chat's rows, and rows with animations off,
appear at once.

`tests/chat_layout_test.py` tests that a long chat with very tall rows opens
without freezing the window, in a tab brought to the front and when open at
start, and that a tab in the back lays out no rows; that long tool output
starts closed and opens in the Viewer (the next replacing it), that a
tall reply's row, scrolled away from and back to, is made again, and that an
edit to a minified file has its long line cut in the approval request, with
"Show the full diff" opening it whole in the Viewer, and starts closed; and
that the agent's window screenshot shows the whole window, tab bar too,
from the tab in front only; and that a message and reply with a 300 KB word
without spaces show in seconds, wrapped anywhere in that paragraph and code
block only, and kept whole (`chat-layout-long-word.png`).

`tests/people_test.py` tests the pixel people headless: the `pixel_person`
tool and the line in a new chat's instructions while the agent hasn't
chosen, the tool's checks, a second choice refused and the next chat
neither offering nor asking, a look from before shirts adding only a
shirt, once, `get_dressed` (once a day, designing counting as that day's,
its checks, the new day's line sent once and never shown in the chat,
also after reopening it, and the setting off), the drawing (every pose of eight looks, bottoms and
holiday hats among them, pixel for pixel as
DroidACP's preview tool draws them from our copy, when DroidACP's folder
is there, still and at 36 moments covering every frame of the dots and the
Zzz and a blink, for two tabs; and the default look before an agent
chooses), a person in a window moving only when animated, shown and in a
pose that moves, and Settings'
"Let It Choose Again" (with a
screenshot), after which a new chat offers it again. A phone hearing the
choice is in `tests/phone_test.py`.

`tests/notes_test.py` tests notes between the tabs' agents headless (two
tabs, alpha and beta): notes_read, a note to an idle agent starting its turn,
left out of its chat (the reply shown), refusals, notes waiting
with turns off (and the tab's mark), `wake_me` on notes, two agents pinging
each other stopping after 8 turns in a row without marking the tab in the
back, showing the notes when asked, `/all` (now to the idle tab, when its
turn ends to the working one, marked in the chat), `/msg` (the tabs
offered as names are typed, only the named tab getting it, a name that is
no tab's) and a note to "all", the
notes' file and the log;
`app_status`; `read_log`'s `qml` source (a warning, a repeat only once,
no `console.log`); `MAIN.md` in the agent's instructions (copied in,
then only pointed to once it grows past 16 KB); and the last chat's recap
for a new chat passing over the chat open in the other tab.

`tests/ui_test.py` tests the agent's test window headless (four runs): what
`ui_start` refuses (phone access, a bad size, unknown arguments), reading the
items (ids first, the message box named by its hint, an icon button by its
tooltip, flat lists for filters), taps, typing and sending a prompt to the
test window's mock agent, waiting, a screenshot, an item's details, keys and
the errors; a test window of another QML file (a long press, a click, a
stale id, typing with Enter, scrolling a list, its QML warning told to the
agent); the test window closing with the app, its folder removed; and the
tools not offered to a chat elsewhere.

`tests/steer_test.py` tests messages sent while the agent works, headless,
with two tabs: one agent takes them into its turn, the other can't, so they
wait above the message box (one dropped, one taken back, the rest sent when
the turn ends); a command waits too; and a reopened chat still marks the
message sent into the turn. Screenshots are saved in the run's folder.

`tests/settings_test.py` tests Settings in areas, headless: from the files,
that the three places a setting goes in agree (each key on one page only,
the window's keys, main.xml, a use in the QML); then in the window, that every page loads with
the saved values, Apply saves changes on two pages, and the search finds a
page by a check box's words, a form label or its name. Screenshots are
saved in the run's folder.

`tests/tools_test.py` checks the safeguards on the app's own tools
(`src/agenttoolrules.cpp`), headless, in each
setup the tool list depends on (screenshots, restart_app, the terminal,
notes, phone access, the ui_* tools, the language-server tools): every tool sits in one group ("read",
"seen" or "asks") with a readOnlyHint that agrees, and what the agent reads
(the server's instructions, which name only the tools offered, the tools'
descriptions, the chat's instructions and the welcome) names only tools it
can call. A third run has the agent ask before each tool: the app answers
for the "read" and "seen" tools itself, never for a command that only
mentions one, and asks the user about the rest.

`tests/options_test.py` tests that each agent's picks are remembered,
headless, with two tabs: picks made in one chat come back in the next chats
in that folder, before the first message; an effort the new model doesn't
offer is skipped; the permission mode isn't kept; another folder keeps the
defaults.

`tests/restart_test.py` tests the scheduled restart headless (two runs, the
time ten times as fast, a fake cmake): a failed build calls it off and the
working agent hears so; called off by the user; the full countdown, with one
idle agent, one working whose adapter takes messages during a turn and one
whose adapter can't; the build again at the end; the turn it cuts; and after
the restart, every chat back and only the cut one told to carry on.

### Layout

```
cmake/BuildNumber.cmake    the build number, made on every build into build/generated/plasmallm-build.h
bridge/                    plasmallm-mcp-bridge: the app's tools over stdio, for agents without HTTP MCP (Qt Core and Network)
src/                       C++ QML plugin (io.github.plasmallm.backend); Qt only, no Plasma
  jsonrpcpeer.*            newline-delimited JSON-RPC 2.0 over a child process's stdio
  agentsession.*           the ACP client: handshake, sessions (new, list, load), prompts, updates, fs/*, permissions
  agenttestwindow.*        the agent's test window: starts plasmallm-preview --agent-tools and passes the ui_* tools to it
  chatmodel.*              the conversation as a list model (coalesced updates)
  chatmemory.*             each folder's last chat and bookmarks
  claudesessions.*         reads Claude Code's transcripts for History details (last prompt, last write)
  mcpserver.*              the MCP server (HTTP on 127.0.0.1) that gives the agent the app's tools
  diagnosticlog.*          a chat's diagnostic log, while the user has it on: everything exchanged, timed, and a summary
  workplaces.*             where the agent works in a chat (its edits, its commands' leading cd), which the code tools follow
  screenshots.*            window and desktop screenshots for the screenshot tool
  todolist.*               the to-do list (TASKLIST.md): parsing, edits, the agent's tools
  phonehost.*              phone access: DroidACP over Tailscale (WebSocket ACP, owner check, folder list)
  noteboard.*              notes between the window's agents; agentnotes.cpp has their tools and delivery
  qtmessages.*             Qt's and QML's warnings copied into the log (read_log's qml source), in the window
  appstatus.*              what the running app is and what a restart would change (app_status)
  adminrestart.*           the scheduled restart (/restart): the countdown, the warnings to the agents, the build
  agentcatalog.*           the agents a tab can run: Claude, the ACP Registry's (agents/registry.json built in), the user's own
  phonetablet.cpp          phone access's tablet: the "tablet" MCP server, passing calls to the tablet's companion
  phonefiles.cpp           the tablet's shared folder: list_files, get_file and put_file, copied in chunks
  phoneapps.cpp            apps' own tools (protocol 34): an MCP server per app, passing calls to its companion
  companionapps.*          the apps that offered their tools, remembered (apps.json), for Settings and new chats
  phonetodo.cpp            a folder's to-do list for devices, read only, and word when it changes
  phonestorage.cpp         files between devices and a chat's folder, a folder's list and journal, a new chat's folder made
  phonehistory.cpp         a chat's history for devices: all of it, or its last messages and earlier pages
  phoneblast.cpp           blast_radius's card for devices, and their "Not a problem"
  planusage.*              the Claude plan's use (5-hour session and week), from Claude's usage updates, for every tab
  chatsearch.*             the agent's chat_search tool: Claude's transcript or the app's record of the chat
  journal.*                the project journal's files: one per day, keyed by the repository, read, searched, private details out
  promptcache.*            a Claude chat's prompt cache, from the end of its transcript: the last request's time, tokens and TTL
  skilltexts.*             the skills whose texts Claude Code attached again after a compaction, from the end of its transcript
  codemap/                 the code map (code_map): the outline, imports, names called for you, the map; Qt Core only
  codemap/tests/           its tests (codemap_test), ported from Kognit
  lsp/                     language servers for go_to_definition, find_references and find_implementations; Qt Core and Network only (from Kognit)
  lsp/tests/               its tests (lsp_test), with fake_lsp.py standing in for a server
  blast/                   blast_radius's check: what changes may have broken, from two code maps, a git commit's, a server's word (from Kognit)
  blast/tests/             its tests (blast_test, blast_lsp_test) and blast_time, which times it on a real project
  testrun/                 run_tests' module: running a project's tests, reading what the runner printed or its JUnit XML, comparing with the last run; Qt Core only (from Kognit)
  testrun/tests/           its tests (testrun_test)
  agenttests.cpp           run_tests and test_setup in the app: the approval, the card, the answer and the result that comes later
  testqueue.*              the tabs' test runs taking turns, and what git says changed since the last one
  testsetups.*             the approved test commands (test-setups.json), and each folder's last result and logs, and the copy of a commit for `since`
  git/                     git as the app needs it: a project's worktrees, which one the code tools read, and a copy of a commit to test in; Qt Core only (from Kognit)
  git/tests/               its tests (git_test), with real repositories
  agentblast.cpp           blast_radius in the app: the map at each turn's start, the check at its end, the card and "Not a problem", the agent's message and tool
  agentactivity.cpp        what each agent is doing, in one word, for the pixel people
  agentusage.cpp           the agent's own usage: context_check (with the measured tokens and RTK's day), week_check, and the warning at 80%
  tokenlog.*               what each turn used: its real counts, cost and tools' results by size, a line a turn in <data>/plasmallm/tokens
  agentjournal.cpp         the project journal in the app: journal_write and journal_read, the reminder, the entry handed back
  agenttoolrules.cpp       the app's tools in groups, and the check that the agent reads only of tools it has
  commandstart.*           how a shell command starts ("git commit"), for an "Always allow" covering every such command
  tests/                   its test (commandstart_test)
  pixelpeople.*            the agents' pixel people: the pixel_person tool, people.json, Settings' list
  agentkeys.*              API keys per agent (Settings → Keys, keys.json), given to the agent as environment variables
  pixelsprites.*           drawing them, as DroidACP does (a port of its PixelPeople.kt), and the PixelPerson QML item
  people/sprites.txt       a copy of DroidACP's sprite file
  filetreemodel.*          lazy, watched project tree
  linediff.*               line diffs for edit tool calls
  livesessions.*           the Claude Code sessions running elsewhere (~/.claude/sessions), so a chat isn't opened twice
  fileutils.*              file helpers for QML (kinds, icons, reading, clipboard)
package/                   the app's QML UI and its list of settings with their defaults (main.xml)
preview/                   plasmallm-preview: the UI in a normal window, with saved settings and tabs
  ProjectTab.qml           one tab: a folder with its own agent and the UI
  agentinspector.*         the test window's side of the ui_* tools: its items, locators, taps and keys
tests/mock_agent.py        scripted ACP agent for testing
tests/phone_test.py        headless test of phone access (with tests/fake_tailscale.py)
tests/tablet_test.py       headless test of the tablet tools, with a fake tablet companion
tests/apps_test.py         headless test of an app's own tools (companion protocol 34), with a fake app
tests/elsewhere_test.py    headless test of reopening and History for a chat another Claude has open
tests/tabs_test.py         headless test of the window's tabs, with a phone following the one in front
tests/own_tab_test.py      headless test of devices each following their own tab (companion protocol 25)
tests/remote_test.py       headless test of Remote Control and turns from the Claude app
tests/fake_tmux.py         a stand-in for tmux in the tests (the window number of a Claude in tmux)
tests/clock_shift.c        preloaded into the app by prompt_cache_test: its clock moves on and its timers don't, as after sleep
tests/markdown_test.qml    chat Markdown as Qt renders it (raw HTML that would swallow text)
tests/terminal_test.py     headless test of the Terminal tab and the agent's terminal tools
tests/show_test.py         headless test of the agent's show and get_selection tools
tests/wake_test.py         headless test of the agent's wake_me tool
tests/journal_view_test.py headless test of the Journal tab: by day, search, all projects, live from the files, a click, Show more, Markdown
tests/todo_test.py         headless test of the To do tab's list and animations
tests/chat_motion_test.py  headless test of the chat's animations
tests/chat_layout_test.py  headless test that a long chat with a very tall row doesn't freeze the window
tests/notes_test.py        headless test of notes between the tabs' agents, /all and /msg, app_status and QML warnings in read_log
tests/people_test.py       headless test of the pixel_person tool, Settings' pixel people, and the drawing against DroidACP's
tests/ui_test.py           headless test of the agent's test window and its ui_* tools
tests/restart_test.py      headless test of the scheduled restart (/restart): the warnings, the build, the turns it cuts
tests/steer_test.py        headless test of messages sent while the agent works: into its turn, or waiting for its end
tests/looks_test.py        headless test of the reminder to look at several things at once
tests/options_test.py      headless test of each agent's picks (model, effort…) kept per folder and set again
tests/settings_test.py     headless test of Settings in areas: the three places a setting goes, the pages, Apply and the search
tests/tools_test.py        headless test of the safeguards on the app's own tools: groups, and naming only tools offered
tests/lsp_tools_test.py    headless test of go_to_definition, find_references and find_implementations, with a stand-in language server
tests/diagnostic_log_test.py headless test of a chat's diagnostic log: the files, the summary, the agent told, a restart
tests/build_number_test.py the build number and version: the script on throwaway repositories (bN, bN+, dev, 0.2.N, not rewritten), and --version
tests/run_tests_test.py    headless test of run_tests and test_setup: the approval, results, late results, taking turns, stopping, the card
tests/since_test.py        headless test of "did I break it?": run_tests with since, the copy of the commit, prepare, folder
tests/worktrees_test.py    headless test of the code tools following the agent into a git worktree: the note, the argument, blast_radius
tests/agents_test.py       headless test of tabs with other agents, from a phone: the list, a new tab, show and close, a restart
tests/welcome_test.py      headless test of the tour for an agent new to a project: once per agent and folder, the setting
tests/copy_test.py         headless test of right-click → Copy in the chat and the Viewer, and closing its files
tests/skill_texts_test.py  headless test of the line about skill texts after a compaction, and its link to a new chat
tests/history_test.py      headless test of shorter histories for phones: last messages, earlier pages, the 4 MB cap, pacing
tests/resume_test.py       headless test of opening a chat with session/resume, its history from Claude's transcript
tests/compact_test.py      headless test of compacting earlier: the setting, compact_after_turn, chat_search, code_map, the header's point
tests/switch_test.py       headless test of switching the model and effort at a compaction: the card, now, at the next one, keep; on devices (protocol 30)
tests/usage_test.py        headless test of the agent's own usage: context_check, week_check, the warning at 80% into a turn or with the next message
tests/tokens_test.py       headless test of the token log: each turn's real counts, cost, compaction and tools by size, context_check's breakdown, RTK's day (fake_rtk.py)
tests/journal_test.py      headless test of the project journal: journal_write and journal_read, the reminder, the tab's entries back after a compaction and in a new chat
tests/prompt_cache_test.py headless test of the prompt cache: the pixel person's meter from the transcript, compacting before cold (once, not small, 5-minute or cold chats), the cache and the plan's use in phones' state
tests/blast_test.py        headless test of blast_radius in the app: after each turn, the card, "Not a problem", the tool, the setting
tests/blast_phone_test.py  headless test of blast_radius's card on devices: live, in the history, "Not a problem" from a device
tests/run_all.py           runs the suites side by side, leaving two threads free; removes their folders when all pass
3rdparty/qmltermwidget/    the terminal (Konsole's, for Qt Quick), as io.github.plasmallm.terminal; Unix only
tests/headless.sh          the preview offscreen with the mock agent, in a throwaway home
scripts/acp-schema.py      shows ACP types from the protocol's JSON schema
scripts/                   run, add-launcher
```

### Where this could go

The C++ backend uses only Qt, so it would build on Windows and macOS as it is.
The QML uses Qt Quick Controls and Kirigami, with no Plasma components, so
the window is on its way to a standalone app for all three systems. The name
can be decided then.

### Not done yet

- More tools for the agent: opening a file in the viewer for you to look
  at, reading what you selected there, a camera button that attaches a
  screenshot to your own message.
- Forking, renaming and deleting saved chats (Claude's adapter supports
  forking and deleting).
- ACP's client-side terminals (`terminal/*`). Claude runs its commands
  itself (the tool cards show their output); the Terminal tab is shared
  through the app's own tools instead.
- A built-in terminal on Windows (qmltermwidget needs a pty).
- ACP v2, which is still experimental; the adapter speaks v1 too.
- Audio input.
- A direct-API mode that doesn't go through an ACP agent.

## License

GPL-2.0-or-later (the text is in `LICENSE`). `3rdparty/qmltermwidget` keeps
its own licences, listed in its folder.
