# Worktrees: the code tools read where the agent works

`src/git/` comes from Kognit. The app's side is in `agentsession.cpp`
and `workplaces.*`.

## Why

On 2026-11-30, an agent spent an evening on a large Godot project in a second
git worktree of it (`git worktree add ../app-coop coop-save`). 205 of
its 236 commands began with `cd` into it.
- code_map, blast_radius and the language servers read only the tab's
  folder, the main worktree. So the one code_map call, for a function added
  in the worktree, answered "No definition named …".
- From then on the agent searched by hand: 132 searches.

The write-up is in `~/.local/share/plasmallm/diagnostics/<project>/`, on the
user's laptop only.

## The rule: which folder a tool reads

`Git::pickFolder()` picks the first of these:

1. **The tool's `worktree` argument.** It can be a worktree's folder (full,
   from `~`, or from the tab's folder), its folder's name, or its branch.
   Two worktrees whose folders share a name need a path.
2. **The worktree holding the file asked about,** when it's a full path.
   A path from the project's folder counts from the folder picked here.
3. **The worktree the agent last worked in.** That's the one it last edited
   in or `cd`'d into (`Git::Tracker`).
4. **The tab's folder.**

The rule's details:
- **The matching folder:** a worktree is read at the folder that matches
  the tab's. The tab on `app/client` reads `app-coop/client` when there is
  one, else `app-coop`.
- **It says so:** an answer from any folder other than the tab's says
  which on its first line. For example: "From the worktree
  ~/Documents/app-coop (branch coop-save), where you've been working; the
  worktree argument picks another."
- **When nothing is found,** code_map's "No definition named …" names the
  project's other worktrees (`Git::otherWorktrees`). No other map is built
  for it.
- **A worktree that can't be read is refused** with the list. That covers
  one that doesn't exist, a clone, a folder outside git, and a worktree
  whose folder is gone.

**Only worktrees of the tab's own repository.** A language server runs some
of the project's code: rust-analyzer its build scripts and macros, Godot
its tool scripts and plugins. So a worktree is trusted as the project is,
and no other folder is. A clone is another repository, so it's never
followed.

## Following the agent: `Git::Tracker`

The app tells it about each edit's path (`edited`) and each command's
leading `cd` (`movedTo`).
- **An edit or cd into the tab's repository** is where the agent works now,
  in whichever worktree that is.
- **An edit in another repository** is `elsewhere`, and the answer says so
  (the agent's third suggestion): "You last edited in ~/x, which isn't this
  project or one of its worktrees: this is from …". A cd elsewhere is only
  a look around, so it changes nothing.
- **Edits outside any repository change nothing.** That covers /tmp, the
  agent's notes, and the shared tools. Nor does the home folder's own
  repository, for those who keep their settings in git.
- **The tab's folder changing** forgets it all. So does a new chat (the app
  starts a new Tracker).

Where a file is in git comes from git's own files: a `.git` folder, or a
`.git` file naming the worktree's git folder, whose `commondir` names the
repository's. No git runs for that, so it's cheap on the window's thread.
The list of worktrees comes from `git worktree list --porcelain -z`.

## What each tool does with it

- **code_map:** the map of the folder picked. `CodeMap::shared` keeps 4
  maps, so moving between two worktrees doesn't read them again and again.
- **go_to_definition, find_references:** the folder's own `Lsp::Manager`,
  since managers are already one per folder.
  - **One heavy server of a kind per repository:** a clangd or
    rust-analyzer starting in one worktree politely stops the same kind's
    in a sibling worktree, if nothing waits for it. That holds whatever the
    memory, so four worktrees never mean four rust-analyzers (3.5 GB each
    on Kognit). A clone is another repository, so its server runs side by
    side.
  - When memory is small, the stricter rule still holds: one heavy server
    at all.
- **blast_radius:**
  - The map from the turn's start is the followed folder's.
  - A worktree with no map from the turn's start is compared with its last
    commit, and says so.
  - `Report::note` comes first in its text.
  - `Report::checked()` says what was checked, so an answer with nothing
    in it says whether a language was covered: "Checked by name: 12 changed
    files (GDScript 10, Godot scenes 2)."

## In the app

- `src/workplaces.*` records where the agent edits and where its commands
  `cd`, skipping replays, and feeds them to `Git::Tracker`. Both start
  again with the chat's changed files, and when the tab's folder changes.
- `AgentSession::pickCodeFolder` serves the four tools, with one
  `Lsp::Manager` for each folder read. A relative `path` is from the folder
  picked.
- **blast_radius at the turn's end:** the followed folder against its
  start map. Any other worktree the turn edited or `cd`'d into is checked
  against its last commit, and says nothing when nothing changed there
  (a turn that only `cd`'d into it). "Not a problem" marks are kept per
  project. The
  card and phones put the note last, not first: DroidACP's `BlastReport`
  and BlastCard.qml read the lines after the findings as notes. The
  agent's message keeps it first.
- The chat's start lists the worktrees when there's more than one.
- Tested by `tests/worktrees_test.py` (14 checks): a real repository, a
  worktree on a branch, and another repository.

## Tests

`src/git/tests/worktrees_test.cpp` (`git_test`, 15 tests) makes real
repositories with git in a folder of its own, away from the user's git
settings. They hold a main worktree, one on a branch, a detached one, one
inside the main one's folder (as `.claude/worktrees/` does), a clone, and a
plain folder.

Every rule was broken on purpose once, and each break was caught. That
covers git_test, the worktree test in lsp_test, blast_test's two report
tests and the code map's not-found hint: 23 rules. Godot without its editor
adds 15 more, with the fake playing both Godots (`--port {port}`,
`--listen-after`, `--term-file`). lsp_test has 124 tests, and all of them
pass under the address and undefined-behaviour sanitizers.

## Godot without the editor open

The agent's eighth suggestion, the one it wants most. Done on 2026-11-30, in
`src/lsp/` (docs/lsp-tools.md, Godot):
- **When nothing on 6005 serves this folder,** one of ours is started for
  it on a free port: `godot --headless --editor --path <folder>
  --lsp-port <port>`. That covers no editor open, and an editor with
  another project or worktree open.
  - The port is never 6005, so the user's own editor can still have 6005.
  - It's stopped after 10 idle minutes.
  - There's one per worktree, and at most one in a repository at a time,
    since it counts as heavy.
  - The user's editor is asked first at every start.
  - Its editor settings go in a folder of the app's, not ~/.config/godot.
- **Tried with the real Godot 4.7.2,** on a throwaway project: the first
  definition came 2.4 s after the question, it held 771 MB, references
  were right, and it stopped itself when idle.
- **The user's word (2026-11-30):** a Godot opened in the background, or
  minimised, is fine too, should headless not do.
- **What it costs:**
  - Godot's editor runs the project's `@tool` scripts and enabled
    plugins, as rust-analyzer runs build scripts. The Godot switch in
    Settings turns it off.
  - It writes `.godot/`, and `*.uid` files beside scripts that have none.
  - A worktree never opened in Godot imports its files first, and
    questions say "still opening" meanwhile (up to 3 minutes for its
    port).
  - The user opening Godot's editor on the same folder while ours runs
    means two editors on one `.godot/`. Ours stops after 10 idle minutes.

## Later

- Counts by owner for `Owner.name` (161 "calls" of a common method name
  in a large Godot project).
- Names used only in strings, listed apart in `unused`.
- "Unused here, used on branch X".
- Which tests reach a function.
