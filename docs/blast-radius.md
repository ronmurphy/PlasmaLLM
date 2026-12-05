# blast_radius: what a turn's changes may have broken

TASKLIST item 50 (2026-11-29). Designed with Kognit.
**Slices 1 to 4 are built** (2026-11-29): 1, 2 and 4 from Kognit,
3 in the app.

## What the user gets

When an agent's turn ends, the app checks what the turn changed. If
anything looks broken, a card in the chat lists it, in the user's format
(file > name > line - reason):

```
blast radius has found:
src/main.rs > alpha > 12 - alpha() was removed from src/lib.rs; still called here (rust-analyzer)
src/view.cpp > load > 40 - load() takes 2 arguments now; given 1 (by name)
src/app.js > ./old > 3 - imports ./old.js, which was deleted
Changed: 6 files. The most used of them: src/lsp/server.h (used by 9 files).
```

- **Only real problems.** Not every change, not style, not unused code
  (`code_map unused` does that), and not type errors (a compiler's job).
- **Each line says how it was checked:** by a language server, which is
  exact, or "by name" (the code map), which may be wrong.
- **A click opens the file at that line.** The phone shows the same lines.
- **The last line is the "core files" part of the idea:** how used the
  changed files are, from the code map's "used by" count, so nobody keeps
  a list.
- **Nothing found:** one line, "No issues found for blast radius", after
  a turn that changed code. Nothing at all after one that didn't.

## What it looks for (first version)

1. **A definition removed or renamed whose name is still used.**
   - "Removed" means it was in the map when the turn began and is nowhere
     in the project now. A definition moved to another file isn't flagged.
   - "Renamed" means removed, with a new definition in the same file at the
     same place. It's said as "renamed load → reload".
2. **A function whose parameters changed, called in a way that no longer
   fits.**
   - The parameters are read from the definition line: how many at least
     and at most, counting defaults. Varargs means no maximum.
   - In C and C++, the defaults are read from the declarations too (a
     header or class body), where C++ writes them. A declaration written
     over several lines is read whole, up to 12 lines.
   - A call is counted only if it opens and closes on one line. Overloads
     (the name defined twice) are skipped.
   - Only for languages where a wrong count is an error, so not JavaScript
     or QML's functions. Anything unclear isn't listed.
3. **A deleted or moved file that's still imported:**
   - JS/TS and Python imports (the code map already follows them);
   - C and C++ `#include "…"` (quoted ones only);
   - a QML import of a folder;
   - a path Godot loads (the run-time slice, below).
4. **What a program looks up only as it runs** (the run-time slice): a
   Godot function or signal named in a string or a scene, and a C++
   property or signal QML uses. No compiler sees these go.
5. **A doc still naming what's gone** (2026-11-30, below): the project's
   Markdown, after everything else.

## How

### Before and after: two code maps, no git needed

The code map is already kept per folder (`CodeMap::shared`), and each map
is read-only once built. It isn't rebuilt piece by piece, though: when the
fingerprint (every file's path, size and time) differs, `Data::read` reads
every file again, holding the map's mutex meanwhile.

- **At the turn's start,** the app keeps the shared map it has. That's
  "before". It's usually unchanged since the last turn ended, so it isn't
  rebuilt. But the fingerprint check alone looks at every file, so this
  runs on a worker thread too. If the user edited meanwhile, it's a full
  build.
- **At the turn's end,** the app asks for the map again: "after". That's a
  full build on every turn that changed something.
- **Slice 1 times both on a big project** (Kognit's workspace).
  Reusing the unchanged files' parts is possible, but not simple, since
  each file's word counts depend on every file's definitions. It's left
  out unless the timing calls for it.
- **Memory:** holding both maps keeps the code's text twice, since each
  map reads it on its own. That's fine for normal projects.
- **Commands' edits count too,** since the map reads the disk. That was
  Kognit's `gitwatch.rs` lesson, here without git.
- **Known limit:** an edit that lands before "before" is read counts as
  before. It's rare, since the model thinks first. Not hidden: the plan
  says so.
- **Other tabs in the same folder** (item 36): their edits during this
  turn are seen too. A finding in a file another tab changed is marked
  "(changed by DroidACP 2)" when item 36's record says so.

### Checking with a language server

Matching by name finds the candidates. Where a server serves the file
(slice 3's `Lsp::Manager`, once a server is switched on), each candidate is
checked exactly:

- **Removed or renamed:** `go_to_definition` at the use. "Found no
  definition" confirms it. A definition found elsewhere (another class's
  `load`) drops the candidate.
- **Parameters:** `go_to_definition` at the call too: leading to the
  changed function confirms it. (Planned as `find_references` on the
  function, but a call that no longer fits may not resolve, so it could be
  missing from them: slice 2 says why.)
- **Limits:** at most 20 server questions per check, and about 30 s in
  all. The rest stay "by name", as does anything StillLoading.
- **Later, not first:** the servers' own errors for the changed files
  (`publishDiagnostics`). They're exact, but the manager would have to
  collect them first.

### Small additions to the code map

Agreed with the code map's lead (PlasmaLLM), who checked them
against `Data`. Kognit builds them in slice 1.

- **`signature`** for each definition: from its line to the `)` closing
  its first `(`, at most about 8 lines, comments removed
  (`CodeMapText::withoutComment`). Wrapped signatures are common in C++,
  Rust and Kotlin, so the definition's line alone isn't enough. It's empty
  when unclear, and the parameter check skips those.
- **`writtenAt(name)`**, giving {rel, line, inside}: where a name is
  written in code. A removed name has no definition left whose uses could
  be counted.
  - No new index is needed: it's a loop over the files, a quick
    `text.contains(name)` first, then `linesWith` (which already leaves
    out comments and import lists), then `functionAt` for the function
    each line is in.
  - It's only asked for the few removed names.
- **`importsOf(rel)`**, giving each import as {the source as written,
  line, target rel or empty}. `Imports::Import::target` already resolves
  JS/TS, components and Python; the import's line is new.
  - For a deleted file, the before map says who imported it, and the
    after map shows that importer still with the same source and no
    target.
  - C/C++ `#include "…"` and QML `import "folder"` aren't read today, and
    need small new scanners. A quoted include resolves against the
    includer's folder first, then by a path ending only one file has,
    since the include paths are in CMake.
  - An import that leads nowhere both before and after isn't a finding.

**C++ declarations:** a header's declaration counts as a use of the
function, not as a second definition, so the overload rule is safe. But
the call check must know a declaration from a call. When the `.cpp` loses a
parameter and the `.h` doesn't, the finding says "declared with 3 in
agentsession.h", not "given 3".

### Where it runs, and who hears

- **The check itself** is a library, `src/blast/`: a function of the
  before map, the after map and the changed files, giving the findings.
  Then come the server checks. It's tested on `CodeMap::of(sources)`, so
  no disk or server is needed.
- **When it runs:** at `turnFinished`, off the window's thread. Only for
  `end_turn`, not a cancelled turn, and not for the app's own prompts
  (`/compact`, the welcome tour).
- **The agent's tool** `blast_radius`, so an agent can check before saying
  it's done. Its `since` is one of:
  - `"turn"`, the default;
  - `"chat"`, which keeps the chat's first map;
  - a git ref: `"HEAD"` is the user's "since the last backup commit".
    The before map comes from git's text of the changed files.
- **Whether the agent hears the findings** is settled below.
  If it does, they go as an app message, marked as from Plasma LLM, never
  an approval. That starts a turn, so there's a guard: at most once per
  message the user sent, and the same finding never twice. It can't loop.

## Slices

1. **The check by name:**
   - `src/blast/` and the code map's additions, with the include and QML
     import scanners;
   - the two maps' build times on a big project;
   - tests on made-up before and after sources: removed, renamed, moved
     (not flagged), parameters, and deleted imports;
   - the text in the user's format.

   About the size of the language-server tools' slice 3.

   **Done 2026-11-29**, in 032f950:
   - `src/blast/`: `blast.h/.cpp` (`Blast::check(before, after)`, giving a
     `Report` whose `text()` is the card), `tests/blast_test.cpp` (22
     tests), and `tests/blast_time.cpp`, which times a real project or
     prints the report for two copies of one. It builds on its own (its
     CMakeLists.txt says how); the app's `src/CMakeLists.txt` gets
     `add_subdirectory(blast)` in slice 3.
   - **The code map's additions** (`codemap.h`): `Definition` gained
     `function`, `fileLocal`, `owners` and `signature`, and the map gained
     `files()`, `text(rel)`, `usedByFiles(rel)`, `writtenAt(name)` and
     `importsOf(rel)`. In `imports.h`: each import's `line`, and
     `scanIncludes`, `scanQmlImports`, `resolveInclude` (with `fileNames`,
     so a big project isn't searched whole for each include) and
     `resolveQmlImport`. The map's own counting doesn't use the new
     readers, so its answers are unchanged: its 82 tests pass as they
     were, with 9 new ones (91).
   - **Checked:** everything passes normally and under the address and
     undefined-behaviour sanitizers, the sanitized check on real projects
     included. Fourteen rules broken on purpose, one at a time, each made
     a test fail.
   - **On real history:** 19 commits from PlasmaLLM, Kognit and a large Godot project, each
     against its parent, gave no false alarm after the fixes below.
     Breaks made on purpose in copies were all found:
     - PlasmaLLM: a C++ method QML calls, removed, found in 16 QML and C++
       files; a parameter added without its 3 callers; a header deleted
       while 3 files include it.
     - Kognit: `gitwatch::take` removed, and `text_at` losing a parameter
       (`Option::take()` and `std::mem::take` rightly left alone).
     - The Godot project: a GDScript function renamed ("renamed to refresh_view") and
       one given a parameter.
   - **Times** (release build, one map's build, then the check):
     | Project | Code files | Build | Check | Memory, both maps |
     |---|---|---|---|---|
     | Kognit | 93 | 70 ms | 10 to 22 ms a commit | 26 MB |
     | PlasmaLLM | 241 | 86 ms | 25 to 43 ms a commit | 31 MB |
     | Godot project | 397 | 333 ms | 21 to 340 ms a commit | 123 MB |
     | Qt's headers | 4,632 | 750 ms | 7 ms unchanged | 258 MB |

     The fingerprint alone (a kept map) takes 2 to 35 ms. So reusing the
     unchanged files' parts isn't needed: a full build on the worker
     thread is fine.

   Decided while building:
   - **A name is used from its own languages only,** and QML from C++
     (types, properties and `Q_INVOKABLE` methods), not the other way.
     A deleted QML component's name in a C++ test's string was a false
     alarm. C, C++ and Objective-C are one family, as are JavaScript,
     TypeScript, components and QML, and Kotlin and Java.
   - **A qualified use counts through its own module or namespace:**
     `gitwatch::take` for take() in gitwatch.rs, `LineDiff::Result` when
     the definition's file mentions `LineDiff`, but not `std::fmt::Result`.
     The qualifier is read from the line, since the code map gives one
     only for a type's (capitalised) name.
   - **A method called after a `.`** counts only in a file that names its
     type, as the code map counts it, and never when the language has a
     method of that name (`items.size()`). A function that belongs to no
     type isn't called after a `.` in C, C++, Rust, Java or C#.
   - **A call is listed only if it fitted before,** so a misread call, or
     one that was wrong already, isn't blamed on this turn. Calls with
     named or spread arguments (`save(p, tries=2)`, `f(*args)`) aren't
     counted, nor are calls over several lines.
   - **At most 5 places per name and reason, 30 in all**, then one line:
     "(and 437 more: update_view 331, dismiss 106)". A renamed function
     used in 78 files gave 447 lines before this.
   - **The outline missed some C++ definitions:** a comment after the `)`,
     arguments wrapped onto the next line, or a body on the same line. The
     map then had no definition to compare, so a comment added after a
     `)` would make a function look removed. Fixed with slice 3
     (docs/code-map.md, the outline's changes): 103 more definitions found
     on five projects, all real, and PlasmaLLM's last 90 commits still
     give no false alarm.
2. **The server checks,** through `Lsp::Manager` with the fake server: the
   limits, the time limit, StillLoading. Smaller.

   **Done 2026-11-29**, in 032f950 (its `src/lsp` part in e1b255a):
   - `Blast::confirm(report, manager, done, options)` (`src/blast/
     confirm.h`), in a library of its own, `plasmallmblastlsp`, since it
     needs `src/lsp` and Qt Network; the check itself stays Qt Core only.
     On the window's thread, as the manager. `done` comes once, from the
     event loop, never before `confirm()` returns, also when the manager
     goes meanwhile.
   - **What it asks:** a definition at each place listed (not
     `find_references`, below), in order, at most 20 (`MaxQuestions`) and
     30 s in all (`MaxServerMs`). The servers are told of the changed
     files first.
     - **Removed but still used:** no definition found confirms it, and
       the line says the server's name: "(rust-analyzer)". A definition
       outside the project (`Option::take` for a removed `take`), or on a
       line that still names it, shows the use is of something else. It's
       left out and counted: "(rust-analyzer showed 2 more were fine.)".
     - **A call that no longer fits:** leading to the changed function
       confirms it; leading only outside the project, it's another
       function's call, left out.
     - **Imports and C++ declarations** aren't asked about: the files and
       the lines tell already.
     - **Anything unclear changes nothing:** an error, no server, a server
       taking in a change ("content modified"), or one still reading the
       project that finds nothing (clangd answers while indexing).
   - **Only servers already running are asked** (`ServerCheck::
     startServers`, false by default). A turn's end shouldn't start
     rust-analyzer, which takes minutes and a lot of memory on a big
     project, and the app's own gate (`lspServerOn`) then holds by itself.
   - **Why a definition at the call, not the references:** a call with the
     wrong number of arguments may not resolve in clangd, so it could be
     missing from the references. Leaving it out would drop a real
     finding. A definition that finds nothing changes nothing instead.
   - **In src/lsp:** `Manager::definitionPlaces()`, a question no longer
     going before a change it was told of, and the tests' runner deleting
     what tests let go of (docs/lsp-tools.md, "Added for blast_radius's
     slice 2").
   - **Tests:** 10 in `tests/confirm_test.cpp` (`blast_lsp_test`), against
     the fake as rust-analyzer and as clangd. Ten rules broken on purpose,
     one at a time, each made one fail. They pass under the address and
     undefined-behaviour sanitizers with no leaks, and 8 runs in a row
     passed, 3 of them beside two other test runs. The app's backend
     builds with the changes.
   - **Not tried with a real server:** none is switched on yet. That's for
     LSP slices 4 to 7, one at a time.
3. **The app's side (PlasmaLLM):** keeping "before" at the turn's
   start, the run at its end, the card, the setting, the tool, and the
   message to the agent with its guard.

   **Done 2026-11-29**, but for the card (below):
   - `src/agentblast.cpp`. **At a turn's start** (the status turning to
     working), `CodeMap::shared(root)` on a worker thread is kept as
     "before"; the chat's first one is kept too, for `since: "chat"`. Not
     for a `/compact` or the tour, which change no code.
   - **At its end**, only for `end_turn`: the map again, on a worker, and
     `Blast::check`; the same map (no file changed) gives nothing. Then
     `Blast::confirm`, if this folder's language servers were started by a
     question, else the report as it is. A turn that ends before its
     start's map is read is checked once it is.
   - **What the chat shows:** nothing when no code changed; "No issues
     found for blast radius" as an info line; findings as the card
     (below), whether the agent is told or not.
   - **The message to the agent** starts `[From Plasma LLM] `, says it's
     not the user's message or approval, lists the findings in the user's
     format, and asks the agent to fix what's really broken and tell the
     user of false alarms. It goes when the agent is free: after an urgent
     message and what the user sent meanwhile, before a wake or notes.
   - **The guard:** at most once per message from a person (a turn the app
     or a note started doesn't count as one), and each finding
     (`Finding::key()`) once in a chat, findings the tool showed the agent
     included. What isn't told is shown to the user only. So the agent's
     fix turn can't start another.
   - **The setting:** Settings → Tools → "After each turn", `blastRadius`:
     `agent` (the default), `me` (only shown), `off`.
   - **The tool** `blast_radius` with `since`: `turn` (the default),
     `chat`, or a git commit (`Blast::checkSince`). Asked as the turn
     starts, it waits for the start's map. It's in the "read" group, so
     the app approves it itself.
   - **Tests:** `tests/blast_test.py`, 26 checks in three windows, one
     per setting (README, Testing). `run_all.py` also runs `src/blast`'s own
     `blast_test` and `blast_lsp_test` (`blast_check`, `blast_lsp`).
   - **The card** (done 2026-11-29):
     `package/contents/ui/BlastCard.qml`, a `blast` row in ChatModel
     (`appendBlast`, `markBlast`). Each finding's place opens the file at
     that line. "Not a problem" (with Undo) is kept by `Finding::key()` per
     project folder in `plasmallm/blast-not-a-problem.json`
     (GenericDataLocation, beside chats.json), so it isn't shown, told or
     given by the tool again. The card says whether the agent was told, or
     why not. The message to the agent folds to one line under it, and a
     reopened chat, which has no card, still has that line. Not on devices
     yet: DroidACP shows the message to the agent as it always has.
   - **What the card relies on:** `Finding`'s `rel`, `name`, `line`,
     `reason`, `how` and `key()`, and `Report::text()`'s layout: the
     heading, one line per finding in order, then the rest ("(and N more
     …)", "(… showed N more were fine.)", "Changed: …"). The card shows the
     lines after the findings under them, so no line may go between the
     findings.
   - **First, the outline's C++ gaps** (slice 1's note, below) were fixed,
     so a comment added after a `)` doesn't make a function look removed.
4. **`since` a git ref.**

   **Done 2026-11-29**, in 032f950:
   - `Blast::checkSince(root, ref, now)` (`src/blast/commit.cpp`): the
     report since `ref`, `now` being `CodeMap::shared(root)`. Its `since`
     names the commit ("HEAD (2c63989)", or just the hash when a hash was
     given) and its `error` says why it can't: no git, no repository, no
     such commit, or a name that isn't one (`--output=x`, spaces).
   - **The map at the commit** (`mapAtCommit`) is made from `now`: the
     files `git diff` names are read from git (one `git cat-file --batch`),
     those added since are left out, and those deleted since are put back
     if `now` would have read them (`CodeMap::readable`). Every other file
     is `now`'s own text. So what `now` leaves out (too big, ignored, a
     link, not code) is left out of both, and doesn't look deleted.
   - Committed, staged and unstaged changes all count, and a project
     folder inside a bigger repository works (paths from the folder).
     git runs with `GIT_OPTIONAL_LOCKS=0`, so it never takes the index's
     lock from a commit the user is making.
   - **The text** says since when: "blast radius has found, since HEAD
     (2c63989):", "No issues found for blast radius since HEAD (…)", and
     "No code changed since HEAD (…)." in place of nothing.
   - **Tests:** 7 in `tests/commit_test.cpp`, on git repositories made in a
     temporary folder. Nine rules broken on purpose, one at a time, each
     made a test fail.
   - **On real history:** a new script,
     `~/.config/plasmallm/tools/blast-history.sh`, checks each of a
     project's last N commits against its parent in a clone. 355 commits
     (Kognit 120, PlasmaLLM 85, a Godot project 150; 244 changed code) gave two false
     alarms, both fixed (below), then none. Breaks made on purpose in
     clones were all found with `since HEAD`.
   - **Times** (release): the map at the commit costs about as much as a
     build. Since HEAD: Kognit 71 ms, PlasmaLLM 100 to 123 ms, a Godot project 335 to
     713 ms in all.

   Fixed on the way, for every check, not only since a commit:
   - **A name only in a string isn't a use.** In a Godot project,
     `const AMBER` was removed from one file while another had `"AMBER"` as a label and a
     test had `begins_with("AMBER")`. The code map now says when a name is
     only `named` in a string. A function named in a string
     (`connect("hit", self, "_on_hit")`) was never counted, since it isn't
     called: that is for a later slice (below).
   - **Commas that don't separate arguments:** a Rust closure's
     `|dotted, follow|` made Kognit's `lines_with(file, written, |…| …)`
     look like 4 arguments. The splitter now steps over a closure's
     parameters, a Python lambda's, and a type's `<…>` in a call
     (`std::pair<int, int>(1, 2)`, written with no space before the `<`),
     and a bracket left open makes the call unclear. In C, C++, Rust, Java
     and the like, a `'` that doesn't quote one character (`'a`, `1'000`)
     quotes nothing.

### What would make it useful, not only working

Asked with the go for slices 2 and 4. Kognit's answer:

1. **Slice 3 most of all:** the check run at each turn's end and told to
   the agent, so the agent fixes what it broke before the user looks.
2. **What nothing else catches.** In Rust and C++ the compiler finds most
   of these as soon as the agent builds. The value is where a break only
   shows when the program runs: GDScript, QML using C++, Python, JS. Two
   common Godot breaks aren't found yet: a deleted script still
   `preload("res://…")`ed, and a renamed function still connected by its
   name in a string (`connect("hit", self, "_on_hit")`). So are a scene
   (`.tscn`) pointing at a moved script, and QML's `onCountChanged` when a
   C++ property is renamed. That would be a slice of its own. Built
   the same night (below).
3. **Trust:** a "not a problem" on the card, remembered, so the same false
   alarm isn't repeated (slice 3's to decide).
4. **Slice 4** is useful at once: since the last commit, across turns,
   the user's own edits and other chats.
5. **Slice 2** helps only where a real language server is switched on,
   and none is yet (LSP slices 4 to 7). Built now, it's ready for then.

### The run-time slice

**Done 2026-11-29**. By Kognit. Not committed.

What a program looks up only as it runs, where no compiler sees a break:

- **Paths Godot loads.** The code map reads them as imports
  (`Imports::scanGodotPaths`): `"res://…"` anywhere in a script, a scene
  (`.tscn`, `.tres`) or project.godot (an autoload's `"*res://…"`), and
  `preload`, `load` and `extends` with a path from the script's folder.
  `res://` starts at the nearest project.godot above. A deleted or moved
  file still loaded is found as an import is: "loads src/ui/sidebar.gd,
  which was moved to src/ui/panels/sidebar.gd". A scene's line with a
  `uid="uid://…"` is left alone when the file moved, since Godot finds it
  by its uid if the `.uid` file moved too (deleted, it's gone either way).
  Only files the map reads count: a deleted image or sound isn't found.
- **A GDScript function or signal Godot calls by name** (`runtime.h`), once
  it's removed or renamed: a string given to `connect`, `call`,
  `call_deferred`, `emit_signal`, `has_method`, `Callable`, `rpc` and the
  like ("Godot still looks it up here"), and a scene's `[connection …
  method="…"]` or `signal="…"`. A string given to anything else (a label,
  `print("reset")`) is no use. The function handed on as a Callable
  (`timeout.connect(_on_timeout)`, `_on_hit.bind(2)`) is found too: that's
  code, which Godot reads as it loads the script.
- **A C++ class's Q_PROPERTY or signal QML still uses.** They aren't the
  code map's definitions (moc writes a signal), so blast reads them from
  the changed C and C++ files: `Q_PROPERTY(… name READ|MEMBER …)`, and
  `void name(` under `signals:` or after `Q_SIGNAL`. One gone, and in no
  C or C++ file any more, is looked for in QML:
  - a property read through an object of its class (`session.running`,
    where the file has `property AgentSession session` or `AgentSession {
    id: session }`), or set in such an object (`running: true`);
  - a signal's handler (`onTurnFinished:`) in such an object, or in a
    `Connections` whose `target` is one.
  A `Timer { running: true }` or a `TextInput`'s `onTextChanged` is
  another object's. A file that declares its own of that name in such an
  object is left alone. One gone where one new one stands in the same
  class is "renamed to".
- These findings are `Finding::atRunTime` (not a Callable's, which is
  code), and `confirm()` asks no server about them: none reads a string
  or a scene for names.

**Not found:** a path or name built at run time (`"res://levels/" +
name`), a C++ object given to QML as a context property (its type isn't
written in the QML), a QML file that reaches an object only through
another file's id, and Q_INVOKABLE methods QML calls (slice 1 finds those
by name, in a QML file that names the class).

**Tested:**
- `blast_test`: 4 new tests (paths, Godot by name, QML using C++, what's
  left alone), `imports_test` 2, `confirm_test` 1. Each of 17 rules broken
  on purpose made one fail. ASan and UBSan clean.
- **History**, `--since` each commit's parent: PlasmaLLM 150 commits, a Godot
  project 150, Kognit 80, its second worktree 80: no findings, so no false alarm.
- **Breaks made on purpose**, in clones: PlasmaLLM's `running` property
  renamed to `active` (11 places in 3 QML files, "renamed to active") and
  `turnFinished` to `turnEnded` (`onTurnFinished` in main.qml and
  ProjectTab.qml); the Godot project's `_rebuild_scene` renamed (its
  `call_deferred("_rebuild_scene")`), `_on_swatch_chosen` renamed (its
  `.connect(_on_swatch_chosen)`), and `sidebar.gd` moved (main.tscn and a
  test still load it). All found.
- Fixed on the way: a QML file's own `running` (ToolCallCard.qml) at
  first kept every `session.running` elsewhere from being found. Now only
  a declaration in an object of the class counts.

### Fixed after item 51's run on Plasma LLM's own code

PlasmaLLM ran blast radius on 6733b25 (2026-11-30): the last 25
commits, and ten breaks made on purpose
(`~/.config/plasmallm/tools/plasmallm-blast-breaks.py`). Kognit
fixed what it found, the same day:

- **A false alarm:** deleting BlastCard.qml flagged HistoryView.qml's own
  `const marked = []` as BlastCard's `marked`. A QML component's property
  or signal is now reached from another file only through an object of
  that component (`BlastCard { told: … }`, `card.told`, `onDismissed:`),
  as a C++ class's is (`Runtime::qmlUses`). A deleted component is found
  where its type is used; its members say nothing more.
- **Missed: a QML property removed while another file still sets it**
  (`told: msg.outcome` in `BlastCard { }`). The code map has a C++ helper
  called `told()`, and a name still defined anywhere counted as not
  removed. Now it counts only where its uses may mean it: in its own
  family of languages (C++ and QML count as one, as QML uses what C++
  hands it), and for a QML component's member, in that component.
- **Missed: `Connections { target: pane.session; function
  onReplayingChanged() }`.** A `target` written as a path now counts by
  its last name.
- **Not named: a deleted file still listed in CMakeLists.txt.** The code
  map reads CMakeLists.txt for the source files it lists
  (`Imports::scanBuildSources`: a path with a source file's ending, from
  the CMakeLists.txt's folder; comments and paths built from variables
  left out), never for names. "src/CMakeLists.txt > phoneblast.cpp > 37 -
  lists src/phoneblast.cpp, which was deleted".
- **Seen on the way, in Kognit's history** (135 commits back): `Tab =>` in
  terminal.rs, egui's `Key::Tab` through `use egui::Key::*`, was taken for
  bottom.rs's removed `enum Tab`. In Rust, another file uses a module's
  item only if it writes the module as a path (`bottom::`) or names it in
  a `use` line; a comment's "the bottom panel" doesn't count. A mod.rs is
  its folder's module.

All ten breaks are right now. History, `--since` each commit's parent, no
findings: PlasmaLLM, a Godot project and Kognit, 150 commits each. Tests: blast 40,
blast_lsp 11, codemap 96; each of 13 new rules broken on purpose made one
fail (`~/.config/plasmallm/tools/break-rules.py`); ASan and UBSan clean;
the app builds. A release map of Plasma LLM takes about 85 ms.

Then the code map's own gaps from the same run (docs/code-map.md, "Fixed
after item 51's run"), which change what blast radius is given:

- The map lists a C++ class's Q_PROPERTYs, signals and enum values. A gone
  signal is now also found where C++ still emits it (`Q_EMIT
  replayingChanged()`, `&Session::replayingChanged`), and a gone enum
  value where it's still used (QML's `AgentSession.AuthRequired` too). A
  gone Q_PROPERTY is left to the Qt check (`qtMembersQmlUses`), which
  finds it where QML reads it: in C++ the bare word is a parameter
  (`setReplaying(bool replaying)`). And a Q_PROPERTY is no stand-in for a
  removed function of its name (`Q_PROPERTY(QString title READ title)`
  with `title()` gone).
- Whether a C or C++ line declares a function (for comparing its
  parameters with the definition's) is the map's now, as
  `Written::declares`. It no longer takes a call through a pointer
  (`session->load(`), a line going on from the one above (`&& valid(t)`),
  `stream >> read(x)` or a `#define`'s body for a declaration.

The ten breaks come out as before; history, 150 commits each of
PlasmaLLM, a Godot project and Kognit: no findings. Tests: blast 41, blast_lsp 11,
codemap 100.

## Worktrees, and what it checked (2026-11-30)

From an evening in a second worktree (docs/worktrees.md):
- **`Report::note`** is the answer's first line when it checked a worktree
  other than the tab's folder ("From the worktree ~/Documents/app-coop
  (branch coop-save)."). `text()` puts it first, only when there's
  anything else to say.
- **`Report::checked()`:** "Checked by name: 12 changed files (GDScript
  10, Godot scenes 2).", the most first. The tool's answer adds it, so an
  answer with nothing in it says whether a language was covered. It isn't
  in `text()`, so the card and the companion protocol's text are as they
  were, and `Finding::key()` doesn't change.

## Docs that still name what's gone (2026-11-30)

From a list of tool ideas. When a
change removes or renames a definition, or deletes or moves a code file,
a doc that still names it is a finding of its own kind
(`Finding::Kind::InDocs`), after the code's, in the same order in `text()`
and `findings`. Its `rel` is the doc, and its other fields are a
finding's as ever, so the card, the phones and "Not a problem" take it as
they are. No language server reads docs, so none is asked about it.

- "docs/worktrees.md > otherWorktrees > 41 - otherWorktrees() was renamed
  to listOtherWorktrees in src/git/worktrees.cpp; this doc still says
  otherWorktrees (by name)"
- "… was removed from src/lib.rs; this doc still names it", "… was in
  src/x.cpp, which was deleted; this doc still names it"
- "src/blast/commit.cpp was deleted; this doc still names it", "src/b.rs
  was moved to src/c/b.rs; this doc still names its old place"

**Only what was defined and now is nowhere,** so it's as precise as the
rest. A name still defined (in another language too: a doc may mean that
one), a language's own method (`size()`), a QML id and a name under 3
letters are left out. **Only written as code:**
- in backticks, or in a fenced block: alone (`` `run` ``), called, with a
  type or module before it (`` `Store::fetch` ``, of one of its own types
  or a variable's `tree.fetch`), or a name that looks like code
  (`pickCodeFolder`, `read_file`). `` `cargo run` `` doesn't name a
  removed `run`, and `` `QFile::exists` `` doesn't name `Store::exists`.
- in a sentence: `Store::fetch` with one of its types, `name::`, or
  `name(` for a name that looks like code.
- a file: its path from the project's folder or the doc's own
  (`../src/a.cpp`, `src/a.cpp:12`), or its name alone in backticks when no
  other file has that name. A moved file's name alone is still right.

**Left alone, as records:** a line the change itself wrote (so all of a
doc it added), a line that also names the new name or place, a ticked
task (`- [x]`), and a changelog (`CHANGELOG`, `CHANGES`, `HISTORY`,
`NEWS`, `RELEASE…`).

The docs come from the code map (`CodeMap::docs`), which keeps the
project's Markdown as read. Since a commit, those changed since are read
from git, as the code is. It can't catch a claim that's no longer true
("Godot only answers while its editor is open"): only names.

A sweep of all docs for names defined nowhere (`code_map`, `stale`) was
left out: PlasmaLLM found 77 such names in our docs, and none had
been in our code. They were planned tools, other projects' names
(`BlastReport` is DroidACP's) and outside APIs (`TerminateProcess`).

Tried on the last 150 commits of Plasma LLM and of Kognit: none had a doc
left naming what it removed (the agents update the docs in the same
commit). In a clone of Plasma LLM, renaming `Git::otherWorktrees` and
moving `src/blast/commit.cpp` found docs/code-map.md, docs/worktrees.md
and docs/blast-radius.md, after the code. Each of its 20 rules broken on
purpose made a test fail; one needed a line added first (a fenced block's
`let f = load_tree;`, which only the fence makes code). A 21st, that a
moved file's name alone stays right, was no rule: a file only counts as
moved when one of the same name was added, so the name is still there
anyway. The tests ran clean under ASan and UBSan.

## From Kognit

- `gitwatch.rs` notes the changed files before each turn and compares
  after, whatever tool made the change. Here the code map does that job,
  so it also works without git.
- Kognit never checked who still uses what changed, so there's nothing
  more to port than the idea.
- Agents rarely call tools that check their own work. That's why the app
  runs this at each turn's end, and the tool is the extra.

## Decisions for the user

Answered 2026-11-29 (the agent hears a report when something is found, else the chat
says "No issues found for blast radius"; the split as recommended):

1. **The agent hears the report** when something is found. The guard
   holds: at most once per message the user sent, and never the same
   finding twice.
2. **When nothing is found,** the chat shows one line, "No issues found
   for blast radius". It's for the user only; the agent isn't woken for it,
   since that would start a turn for nothing. A turn that changed no code
   shows nothing at all.
3. **Who builds:** Kognit builds slices 1, 2 and 4, the code map's
   additions included. PlasmaLLM builds slice 3. Each slice still
   waits for its own go.
