# Language-server tools: go_to_definition, find_references and find_implementations

**A plan, 2026-11-29; slices 1 to 3 and 7 are built, and 4 is tried (see "Slices").**
`src/lsp/` comes from Kognit, and "The app's side" is PlasmaLLM's own.
The decisions are at the end.

## Why

`code_map` matches names, so it can't tell apart:
- two functions with one name (C++ overloads),
- members of different classes with the same name (`changed`, `text`),
- a call through a base class or a template.

A language server reads the code the way the compiler does and answers
exactly. Kognit has had these two tools since commit 015afd5. On a Godot
project's code, they answered where grep also turned up comments and
strings.

## Order (agreed between the two agents)

1. **clangd, for C++**: PlasmaLLM's own `src/`, where most of this
   window's work is and where name matching is weakest. It needs
   `compile_commands.json` (see the decisions).
2. **rust-analyzer, for Rust** (asked for on 2026-11-29). It's
   installed here (`/usr/lib/rustup/bin/rust-analyzer`, 1.99.1), and Kognit
   is in Rust. It needs no `compile_commands.json`, since it reads
   `Cargo.toml`. It's slow to load a big workspace, so `StillLoading`
   matters most here, and it says when it's idle (`experimental/serverStatus`).
   It comes second because it's the server Kognit knows best and it works
   on any Cargo project with no setup, while qmlls needed research and
   Godot then answered only while its editor was open.
3. **qmlls, for QML**: weaker, but `package/contents/ui` is large.
4. **Godot's GDScript server**: its editor's, and since 2026-11-30 one
   started without the editor when that isn't open (Godot, below).

Later, if wanted:
- pyright and gopls: not installed.
- A Kotlin server, for DroidACP: none installed.

## `src/lsp/` (from Kognit)

Laid out like `src/codemap/`:
- Its own `CMakeLists.txt`, with Qt Core and Network only.
- A static library, added through `add_subdirectory`.
- It builds on its own too, with the app's strict flags copied in.
- `tests/` holds `check.h`, `main.cpp`, one `*_test.cpp` per piece, and an
  `lsp_test` program that runs them all. `tests/run_all.py` gets an entry
  for it, as it has for `codemap_test`.

### The API the app calls

As built in slice 3 (`src/lsp/manager.h`, which has the full comments):

```cpp
namespace Lsp {

// One per project folder. Starts servers when first asked and stops them
// when idle, when the last holder lets go, or at stopAll().
class Manager : public QObject {
public:
    // Ok: the answer. StillLoading: ask again in a minute (no error).
    // NoServer: none serves this file here; the text says why, and the app
    // falls back to code_map by name. Error: the text says what went wrong.
    enum class Status { Ok, Error, NoServer, StillLoading };
    using Done = std::function<void(Status, const QString &text)>;

    // The one manager of this folder (written out in full first), shared
    // by every tab on it.
    static std::shared_ptr<Manager> shared(const QString &root);
    explicit Manager(const QString &root, const Timing &timing = Timing(), QObject *parent = nullptr);

    QString root() const;
    // "clangd", "rust-analyzer", "qmlls", "godot", or empty: for offering
    // the tools at all.
    QString serverFor(const QString &path) const;
    QStringList available() const;
    // For a tool's description: "C++ (clangd), Rust (rust-analyzer)".
    QString languages() const;

    // path: from the project folder (or absolute, inside it). line:
    // 1-based. name: the thing as written on that line; column (1-based,
    // UTF-16) is used in its place when given (> 0).
    void definition(const QString &path, int line, const QString &name, int column, Done done);
    void references(const QString &path, int line, const QString &name, int column, Done done);
    // What implements it (2026-11-30, "Implementations" below). NoServer
    // from a server that doesn't answer it, so the app falls back to
    // CodeMap::aboutImplementations.
    void implementations(const QString &path, int line, const QString &name, int column, Done done);
    // definition(), answered with the places themselves, for blast_radius
    // (docs/blast-radius.md, slice 2). An answer given while the server
    // was still reading the project comes as StillLoading, with its places.
    using PlacesDone = std::function<void(Status, const QList<Answers::Place> &places, const QString &text)>;
    void definitionPlaces(const QString &path, int line, const QString &name, int column, PlacesDone done);

    // A file changed on disk (AgentSession's fileChanged).
    void fileChanged(const QString &path);
    // Files commands changed since then (git's list, by modification
    // time), told as fileChanged would. In the background.
    void sweep(const QDateTime &since);
    void stopAll();

    // The server of a kind once asked for, or null: tests, a status line.
    Server *server(const QString &id) const;

Q_SIGNALS:
    // A server has gone (idle, stopAll(), or a crash), for the app's log:
    // "rust-analyzer crashed" and the last 20 lines of its stderr, or none.
    // From the event loop; not from the destructor. Don't delete the
    // manager inside it.
    void serverEnded(const QString &id, const QString &why, const QString &stderrTail);
};

}
```

**The promise:** each question's `Done` is called exactly once, never
before `definition()` or `references()` has returned, and within
`Timing::readyWaitMs` (45 s) plus `answerWaitMs` (15 s). That holds
through a crash, `stopAll()`, or the manager being deleted (then with
Error). `Done` is always called from the event loop on its own, so it may
do anything, even let go of the manager.

The tool's arguments are the same as Kognit's: `path`, `line`, `name`, and
`column` instead of `name`. Agents know a line and a name more reliably
than a column.

### The pieces

- **`lspconnection`: JSON-RPC with `Content-Length` headers**, over a
  process's stdin and stdout (QProcess) or over TCP (QTcpSocket, for
  Godot). ACP's `JsonRpcPeer` sends one JSON message per line, and LSP
  doesn't, so this is a separate class.
  - It matches answers to requests by id.
  - It answers the server's own requests.
  - It passes progress notifications on to the readiness check.
- **`lspservers`: the table of servers**, built in. For each server:
  - the file extensions it serves;
  - how its program is found;
  - its arguments;
  - what it needs before it can answer (clangd: `compile_commands.json`).
- **`lspserver`: one running server.**
  - Starting: `initialize`, then `initialized`.
  - Readiness: whether it has finished reading the project.
  - The documents it has open.
  - An idle timer.
  - Stopping: `shutdown`, then `exit`, then a kill after 2 s.
  - What to do when it crashes.
- **`lspmanager`:** picks the server for a file, starts it on the first
  call, and turns answers into text.
- **`tests/fake_lsp.py`: a pretend server**, from Kognit's
  `tools/fake-lsp.py`. It runs over stdio, or over a port to play Godot.
  - It can be slow to get ready.
  - It can send its own requests.
  - It can crash.

  An optional test uses real clangd on a tiny CMake project, and is skipped
  when clangd isn't installed.

### What Kognit learned (the details that matter)

1. **Answer every request the server sends.** A server waiting for an
   answer can stall. Kognit's answers (`answer_server` in `lsp.rs`):

   | Request | Answer |
   |---|---|
   | `workspace/configuration` | one `null` per item asked for |
   | `workspace/workspaceFolders` | `[]` |
   | `window/workDoneProgress/create`, `client/registerCapability`, `client/unregisterCapability`, `window/showMessageRequest` | `null` |
   | `workspace/applyEdit` | `{applied: false}`, since this client only asks questions |
   | anything else | a "method not found" error |
2. **Readiness.**
   - Most servers announce each piece of work as it begins and ends
     (`$/progress`). Ready means nothing is in progress.
   - rust-analyzer also says outright when it's idle
     (`experimental/serverStatus`).
   - A server that says neither counts as ready after a quiet moment.
   - clangd's background index arrives as progress. Until it ends,
     `find_references` misses files clangd hasn't read yet, so the answer
     says so, for example: "clangd is still indexing (45 %): uses in files
     it hasn't read yet are missing."
3. **Never wait long.** PlasmaLLM's MCP server answers with plain JSON, not
   an event stream. Node's HTTP client, which Claude Code uses, gives up on
   a response whose headers take more than five minutes, and Kognit hit
   that. So wait at most about 60 s for a server to get ready, then answer
   `StillLoading`: "clangd is still reading the project; ask again in a
   minute." The server keeps going meanwhile.
4. **Documents come from the client, not the disk.** A server answers
   about a file from the text sent in `didOpen`.
   - Before each question, open the file with its text from disk. If the
     disk has changed since (size and modification time), send
     `didChange` with the whole text.
   - Keep up to about 50 files open, and close the oldest.
   - PlasmaLLM has no editor with unsaved text, so the disk is always the
     truth. That's simpler than Kognit.
   - For files changed but not open, send `workspace/didChangeWatchedFiles`
     (from `fileChanged`), so clangd's index catches up.
5. **Files up to 8 MiB.** One script of a Godot project is 1.24 MB, and Kognit's
   first limit of 1 MiB refused it.
6. **Positions.**
   - LSP's lines and columns count from 0, and columns are in UTF-16 units
     unless agreed otherwise. A QString is UTF-16, so a QString index is a
     column as it is. Kognit had to convert from UTF-8. Offer only
     `positionEncodings: ["utf-16"]`.
   - `name` is found on the line as a whole word, the first time it
     appears. If it isn't on the line, the error shows the line.
7. **Answers.**
   - A definition comes as a `Location`, a list of them, a list of
     `LocationLink` (take its `targetSelectionRange`), or `null`.
   - References are asked for with `includeDeclaration: true`.
   - Both are shown as `path:line:column` with that line of code, cut at
     about 200 characters. Paths inside the project are relative; others
     (Qt's headers, `/usr/include`) are absolute.
   - At most 100 references, sorted by file and line, ending with "and N
     more".
8. **Lifetime.**
   - Start a server on the first question in a project.
   - Stop it after 10 minutes idle (a constant, to tune). clangd keeps its
     index on disk, so a restart is quick after the first time.
   - Stop all of a tab's servers when it closes, and all of them when the
     app quits, with nothing left running.
   - After a crash, start once more on the next call. A second crash
     within a minute is reported, with the exit code and the end of its
     error output.
   - A server's error output goes to the app's log (`read_log`), keeping
     only the last part.
9. **Paths inside the project only.** The tools answer about the tab's
   project folder. A path outside it is refused, as `code_map`'s are.

### clangd

- **Arguments:** `--background-index --log=error -j=<threadCount()>`.
  The `-j` value is the user's choice in the app's settings
  (`Lsp::setThreadShare`): half the threads, the default and the least,
  or all but one core's threads (two with hyperthreading), never fewer
  than half. On this laptop's 16 threads, 8 or 14. Read when a project's
  server is set up, so one already set up keeps its count. The setting is
  Settings → Tools → "Language servers" (`lspThreads`: `half` or
  `allButOneCore`); a change restarts the servers running in every
  folder (`Manager::restartAllServers()`), so each starts again with it
  on its next question. Its first
  index of Plasma LLM peaked at 2.8 GB with 14 (2026-11-30), and memory
  grows with each thread, hence half by default.
- **It needs `compile_commands.json`.** clangd looks for it in the file's
  folders and their `build/` subfolders, so `build/compile_commands.json`
  is found without a link.
  - Without it, clangd guesses the compiler flags, doesn't find Qt's
    headers, and answers wrongly.
  - So for C++ the answer says what's missing ("No compile_commands.json:
    the build needs CMAKE_EXPORT_COMPILE_COMMANDS, with the user's OK")
    instead of guessing.
- **Its index is written into the project**, at `.cache/clangd/index/`
  (tens of MB here). It has to go in `.gitignore`, which doesn't list it
  yet.
- **Memory** (measured on Plasma LLM, 2026-11-30): about 800 MB, plus
  170 MB per thread while it first reads the project (1.15 GB at `-j=2`,
  2.2 GB at 8), and about 860 MB started again from its index on disk.
  Each file it has open costs more: about 170 MB for the first three (it
  keeps 3 ASTs), then about 55 MB each, 20 MB of it a preamble in TMPDIR,
  which is RAM when /tmp is a tmpfs. So it keeps **8 files open**, not 50
  (50 came to 3.5 GB), and 4 when memory is small (see "Memory, and the
  user's switches" below). `--pch-storage` is no lever: `disk` is the
  default, and `memory` came to the same total.

### rust-analyzer

- **Finding it.** It's usually on PATH through rustup. rustup's stand-in
  program exists even when the rust-analyzer part isn't installed, and
  then running it fails ("Unknown binary 'rust-analyzer'"). So it counts
  as installed only when `rust-analyzer --version` succeeds, checked once
  per run. On Windows and macOS it's in `~/.cargo/bin`, with `.exe` on
  Windows.
- **No setup:** it finds the `Cargo.toml` files under the project folder
  itself.
- **Readiness:** it sends `experimental/serverStatus` only if `initialize`
  offers `experimental: {serverStatusNotification: true}`. With
  `quiescent: true` it's done loading. Loading Kognit takes tens of seconds
  (`cargo metadata`, then reading every crate it uses), so `StillLoading`
  matters most here.
- **Its settings:** it takes them in `initializationOptions`, and also asks
  for them again through `workspace/configuration` (section
  `rust-analyzer`). Answer that request with the same settings rather than
  `null`, the only exception to the table above, so they hold.
  - `checkOnSave: false`, since this client only asks questions.
  - `numThreads` (and `cachePriming.numThreads`): clangd's `-j`, the
    user's share.
  - When memory is small, `procMacro.enable` and
    `cargo.buildScripts.enable` false: 3.1 GB on Kognit instead of 3.6,
    and no build at start (a cold start built for 50 s and peaked at
    4.3 GB). What macros and build scripts generate is then unknown, so
    an answer that finds nothing says so. Fewer threads, no cache priming
    or a smaller `lru.capacity` saved little or nothing (2026-11-30).
- **Noise:** when it loads, it runs the project's build scripts and
  proc-macros (a `cargo check`) in the project's own `target/`.
  - In a project the user has already built, that's mostly done already.
    In a fresh one, it's a build.
  - Turning both off (`cargo.buildScripts.enable`, `procMacro.enable`)
    makes it quiet. It then misses what macros generate (serde's derives,
    for example), but definitions and references of ordinary code are
    still found.
  - *To measure in its slice:* the first load on Kognit with both on, and
    whether it holds up the user's own `cargo build` meanwhile (cargo's
    "waiting for file lock").
- **Memory:** expect 1–2 GB on Kognit, since egui and tokio are large.
  Unlike clangd, it keeps no index on disk, so each start reloads
  everything. The idle time before it stops may want to be longer than
  10 minutes; measure first.
- **Tests:** `PLASMALLM_LSP_RUST_ANALYZER`, like the others.

### qmlls

- **Finding it:** it lives in Qt's own folder (`/usr/lib/qt6/bin` here),
  not on PATH. Look in `QLibraryInfo::path(QLibraryInfo::BinariesPath)`
  first, then PATH.
- **It needs the import paths**: the app's own module
  (`io.github.plasmallm.backend` in `build/bin`) and Plasma's. That means
  `-I build/bin`, or a `.qmlls.ini` with `buildDir`. `.qmlls.ini` is
  already in `.gitignore`.
  - Until then it finds no definition for a C++ property QML reads
    (`session.blastNotAProblem`) or a JavaScript function
    (`Utils.splitMarkdown`). So any server's "found no definition there"
    or "found no references there" goes on: "It reads only its own
    language's code, so ask code_map, which matches names across
    languages" (answers.cpp, 2026-11-30). clangd is the same for a C++
    function only QML calls.
- **To research first:** `package/contents/ui` isn't built with
  `qt_add_qml_module`. So check how far qmlls 6.12's definitions and
  "find usages" reach there before promising anything.

### Godot (from Kognit)

- **Where:** TCP `127.0.0.1:6005`, the editor's setting
  `network/language_server/remote_port`.
- **When:** while the editor is open. Connecting asks nothing.
- **Else, Godot without its editor (2026-11-30, docs/worktrees.md):**
  - **When:** Godot 4 is installed (`godot` or `godot4`, whose `--help`
    names `--lsp-port`), and nothing on 6005 serves this folder. That
    covers no editor open, and an editor with another project or worktree
    open.
  - **What:** one of ours is started: `godot --headless --editor --path
    <folder> --lsp-port <a free port, never 6005>`. It's talked to there
    once it listens (Connection::startListening). It gets 3 minutes to
    open its port, as a project never opened imports its files first, and
    questions meanwhile say so.
  - **Asked first, each start:** the user's own editor on 6005.
  - **Its settings:** on Linux, its editor settings go to
    `~/.local/share/plasmallm/godot/` (XDG_CONFIG_HOME, DATA and CACHE), so
    the user's recent projects and layout are untouched.
  - **Stopping:** Godot ignores `exit` (and doesn't know `shutdown`), so
    ours is sent SIGTERM, then killed if it hasn't stopped. The user's
    editor is only disconnected from.
  - **Heavy:** the kind is heavy now. Tried with the real Godot 4.7.2 on a
    small project: the first definition came 2.4 s after the question, it
    held 771 MB, and it stopped itself when idle.
- **Refuse a Godot that has another project open.** It serves the one
  project its editor has open, whatever it's asked, and names it as it
  starts (`gdscript_client/changeWorkspace`, with `path`). Compare it with
  the project folder, both written out in full, and refuse with "Godot has
  …/other open".
- **Its references include matches in comments**, so the answer says so.

### Memory, and the user's switches (2026-11-30)

The user's word: 8 GB of memory is the least to count on; under that, the
servers load in a way that saves memory, and on something like 4 GB the
user picks which servers run. In `servers.h` and `manager.h`:

- **Small** (`smallMemory()`) is under **7 GiB** of `totalMemory()`, not
  under 8: a computer sold with 8 GB reports about 7.3 to 7.8 GiB, the
  kernel's and the graphics' share taken off. Unknown counts as not
  small. `PLASMALLM_LSP_MEMORY_MB` stands in for the memory, for the tests
  (and for trying "small" on a big computer).
- **When small:**
  - clangd and rust-analyzer use at most 2 threads (`threadCount()`),
    whatever the share;
  - clangd keeps 4 files open (`openLimit()`, from
    `ServerKind::maxOpenSmallMemory`);
  - rust-analyzer runs no macros or build scripts, and an answer that
    finds nothing says so before the code_map hint (`Found::unseen`);
  - **one heavy server at a time** (`ServerKind::heavy`: clangd,
    rust-analyzer). One about to start stops, politely, every other heavy
    one that no question waits for, in every folder's manager and the
    other heavy kind in its own. Each starts again on its next question,
    so nothing is refused; one asked at the same moment runs on.
- **Whatever the memory, one heavy server of a kind per git repository**
  (2026-11-30, docs/worktrees.md). A clangd or rust-analyzer starting in
  one worktree stops, as above, the same kind's in the repository's other
  worktrees (`Git::placeOf`'s `repository`). A clone is another
  repository, so its server runs side by side.
- **The switches:** `setServerOn(id, on)`, all on until the app says
  otherwise. `findServer()` heeds one before the test overrides, and
  answers why ("qmlls is switched off in Settings (Tools)"), so the kind
  drops out of `available()` and a question about its files is NoServer,
  answered with code_map.
- **Restarting one kind:** `restartServers(id)` and
  `restartAllServers(id)` stop and forget only that kind, so switching
  clangd off doesn't make rust-analyzer read the whole project again.
  Without an id, every kind, as for the thread share.

Measured with the shared tools,
`plasmallm-clangd-memory.py` and `plasmallm-rust-analyzer-memory.py`
(their arguments in the tools' INDEX.md).

### Implementations (2026-11-30)

`Manager::implementations()` asks `textDocument/implementation`: what
implements the thing at that place. It's for a third tool,
`find_implementations`, which PlasmaLLM offers only where a
server answers it.

- **What a server gives:**
  - **clangd** (23.1): a class's subclasses, and a virtual function's
    overrides. Asking on a call (`s.area()`) works too. A function that
    isn't virtual, or a final override, gets none.
  - **rust-analyzer** (1.99): a trait's impls, and a trait method's
    implementations. For a struct, its impl blocks, its own included.
  - **qmlls** (6.12) doesn't list `implementationProvider` in its answer
    to `initialize`. Godot's server doesn't either.
- **Who is asked:** `ServerKind::answersImplementations` is true for
  clangd and rust-analyzer. The app offers the tool by it.
  - A question about another kind's file is NoServer before any server
    starts: "qmlls doesn't answer where things are implemented".
  - A server whose answer to `initialize` doesn't say it can (an older
    or other build) is NoServer the same way. Its other questions still
    go to it.
  - On NoServer the app answers with `CodeMap::aboutImplementations`,
    which goes by name (docs/code-map.md, "What extends a type").
- **The client** tells the server it asks this
  (`textDocument.implementation`, with `linkSupport`).
- **The answer** (`Answers::implementationsText`) is listed as
  references are: sorted, counted per file, cut at 100. It starts with
  "2 implementations in 2 files:" and leaves out "the definition
  included". With none, it says what the server answers for, then the
  code_map hint.
- **The fake** (`tests/fake_lsp.py`) answers `implementation` from
  `class X : <word>`, `class X extends <word>` and `impl <word> for X`.
  `--no-implementations` leaves the capability out.

**Checked:**
- Tried with the real clangd and rust-analyzer on two small projects
  (2026-11-30): the answers are as listed above.
- `lsp_test` 128, up from 124: the table's flags, the answer's text,
  NoServer both ways, and the client's capability. Each of its 6 rules
  broken on purpose made a test fail
  (`~/.config/plasmallm/tools/break-rules.py`).

### Windows and macOS

- **Finding programs:** use `QStandardPaths::findExecutable`, which adds
  `.exe` on Windows.
  - clangd comes from LLVM's installer on Windows, and on macOS from Xcode
    (`xcrun --find clangd`).
  - qmlls is in Qt's own `bin` folder everywhere.
- **Stopping:** Windows has no SIGTERM, and `QProcess::terminate` sends
  `WM_CLOSE`, which console programs ignore. So stop with LSP's `shutdown`
  and `exit` first, and `kill()` only after.
- **What a server started survives its kill on Windows.** `kill()` is
  `TerminateProcess` on the server alone, so rust-analyzer's cargo and its
  proc-macro servers would keep running. The counterpart to Unix's session
  is a Job Object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`:
  - start the server suspended (`CREATE_SUSPENDED`, through
    `setCreateProcessArgumentsModifier`);
  - assign it to the job, then resume it;
  - closing the job's handle ends them all.

  This is for the Windows port, and it's the same shape as Unix (from
  PlasmaLLM's review of slice 1).
- **File addresses:** use `QUrl::fromLocalFile` and `toLocalFile`. Servers
  on Windows may send `file:///c%3A/…`, with a small letter and an encoded
  colon. Compare paths with case ignored on Windows, and on macOS, where
  the disk usually ignores case.
- **CRLF files:** `\r\n` is one line break in LSP. Strip the `\r` from a
  line before showing it; columns don't change.

### Slices, one a day

Each slice starts only when the user says so, and ends with its tests
passing and a note of what's done. Builds stay quiet, because the laptop
gets loud: only the slice's own test program, in a build folder of its own,
on two threads (`cmake -S src/lsp -B /tmp/lsp`, then
`cmake --build /tmp/lsp --target lsp_test -j2`). The app itself isn't
rebuilt until the app's side begins.

1. **Talking to a server** (`lspconnection`, and the start of
   `fake_lsp.py`):
   - messages framed with `Content-Length`, whether they arrive split
     across reads or several in one read;
   - requests matched to their answers by id;
   - the server's own requests answered, as in the table above.

   Over stdio and over TCP.

   **Done 2026-11-29**, not committed:
   - `framer.h/.cpp`: bytes to messages and back, with no process.
   - `connection.h/.cpp`: `Lsp::Connection`, with `startProcess`,
     `connectToPort`, `request`, `notify`, `cancel`, `setSettings`,
     `setWorkspaceFolders` and `close`, and the signals `opened`,
     `notification` and `closed`.
   - `tests/fake_lsp.py`, and 31 tests in `lsp_test`.

   Kept from Kognit: the server's own requests are answered as in the
   table above. `*/refresh` and `window/showDocument` were added to it.

   New here:
   - A request that's still waiting gets its error handler called exactly
     once (`ConnectionClosed`) when the connection closes, for any reason.
   - `closed()` is emitted once, with why.
   - On Unix the server runs in a session of its own, so `close()` or
     deleting the connection also stops whatever it started. A test checks
     that, and fails when the kill is left out.
   - A handler may delete its connection.
   - The tests reuse the code map's `check.h` through the include path,
     with a `main.cpp` of their own that has a `QCoreApplication`.
   - `tests/run_all.py` can't run `lsp_test` yet, because the app's build
     doesn't include `src/lsp/` until the app's side begins.
2. **One server's life** (`lspserver`):
   - `initialize` and `initialized`;
   - readiness from `$/progress`, and from a quiet moment;
   - stopping with `shutdown`, then `exit`, then a kill;
   - the idle timer;
   - a crash, then one restart.

   The fake can be made slow, can crash, and leaves a pid file, so the
   tests can check that nothing is left running.

   Never wait on the window's thread (from the review of slice 1). The
   polite stop runs on timers:
   - `shutdown`, then `exit` when it's answered or after 2 s, then
     `close()` (a kill, which doesn't wait either) 1 s after that.

   At quit there's no time for politeness. Language servers keep nothing
   that matters (clangd writes its index files whole), so every server is
   killed at once, all together, with no wait for any of them.

   **Done 2026-11-29**, not committed.
   - `server.h/.cpp`: `Lsp::Server`, made from a `ServerSpec` (a program
     and its arguments, or a port; `initializationOptions`; settings by
     section) and a `Timing`.
     - Calls: `request`, `notify`, `cancel`, `stop`, `kill` and `start`.
     - It tells: `state()` (Stopped, Starting, Loading, Ready, Stopping
       or Failed), `busyWith()` ("indexing: 12/80 (45 %)"), `failure()`,
       `capabilities()` and `generation()`.
     - Signals: `stateChanged`, `notification` and `ended(why)`.
   - `tests/server_test.cpp`: 20 tests. They take about 25 s, because of
     the timers, made short. The fake gained `--slow-init`, `--no-init`,
     `--refuse-init`, `--crash-on-init`, `--progress`, `--status`,
     `--ignore-shutdown`, `--count-file` and `--log-file`.
   - `lsp_test` has 51 tests in all. They passed three runs in a row, and
     two runs side by side, with nothing left running. Breaking the
     "not idle while a request waits" rule on purpose makes its test fail.

   Decided while building:
   - **Idle counts from the last request answered, even while the server
     is still loading.** Ten minutes is far longer than any load, and a
     server stuck "loading" must still go.
   - **What waits when a server ends before it has answered `initialize`
     is failed with why.** A crash, a timeout, a refusal or a stop while
     starting all count. Its notifications are dropped, and the next
     request starts it again.
   - **What's asked while it's stopping waits for the next start**, and
     starts it once the stop is over.
   - **`generation()` goes up whenever the documents the server was shown
     are lost**: a stop begun, a crash, or a kill. The manager opens them
     again for the new generation.
   - **The Godot check isn't here yet** (another project open, refused
     during `initialize`). It comes with Godot's slice. A Server passes
     every notification on, so it can be added there.

   From PlasmaLLM's review, all four points fixed:
   - **A use after free:** a handler that deleted the Server while it was
     stopping during start-up. Every place that runs handlers now checks
     that the Server still exists. The rule, in `server.h`: never delete a
     Server from inside its own signals (use `deleteLater`); a request's
     handler may delete it.
   - **A document shown while Failed was lost**, since the generation
     doesn't change when Failed ends. Notifications now wait for the next
     start while Failed too.
   - **Dropping notifications that wait changes the generation**, as
     losing the server does (`kill()` on a stopped server, say). The queue
     is taken before anyone is told, so what a handler or a
     `stateChanged` slot asks meanwhile is for the next start.
   - **A retry from a handler can't start the server again behind
     `kill()`.** While `kill()` runs, requests fail ("was stopped") and
     nothing starts. Once it has returned, a request starts it as usual.

   Five tests more, 56 in all, passing three runs in a row and once under
   the address sanitizer, with nothing left running. Undoing each fix
   makes its own test fail, the use after free under the sanitizer.
3. **Questions and answers** (`lspmanager`):
   - `shared(root)`, the table of servers, and the environment overrides;
   - opening and updating documents from the disk;
   - `definition` and `references`, with a name found on the line;
   - answers as text, cut at 100 references;
   - `StillLoading` and the promise that `Done` fires once, within about
     60 s;
   - `fileChanged` and the sweep.

   Keeping the promise is the manager's job, not the connection's (from
   the review of slice 1). A deleted `Connection` drops the handlers still
   waiting without calling them, and so does a closed one whose queued
   error is still in flight. So the manager keeps its own list of each
   `Done` not yet fired, and fires what's left when it drops a server.
   A test deletes a server with calls still waiting and checks that each
   `Done` fired once.

   After this slice, PlasmaLLM can start the app's side against
   the fake.

   **Done 2026-11-29**. After this, the Qt side is
   PlasmaLLM's.
   - `servers.h/.cpp`: the table (extensions, how each program is found,
     its arguments, rust-analyzer's settings), the overrides, the
     `--version` check, and clangd's need for a `compile_commands.json`.
   - `answers.h/.cpp`: the name on the line, the places in an answer
     (Location, a list, LocationLinks), and the tool's text. Pure
     functions, tested directly.
   - `manager.h/.cpp`: `Lsp::Manager`, with the API above.
   - The fake gained references, `--links`, `--slow-answers`,
     `--content-modified`, `didClose`, `fake/open` and `fake/watched`. It
     answers only about documents it has been shown, as a real server
     does, so a test that passes proves the file was shown.
   - `tests/answers_test.cpp` (11 tests) and `tests/manager_test.cpp` (23).
     `lsp_test` has 90 in all, taking about 21 s. They passed three runs in
     a row, two runs side by side, and one under the address sanitizer,
     with nothing left running. Eleven rules broken on purpose, one at a
     time, each made a test fail.
   - On this laptop, with no overrides, clangd, rust-analyzer and qmlls
     are found in 10 ms, `rust-analyzer --version` included.

   Decided while building:
   - **`Done` always comes from the event loop**, posted to the
     application, not called in place. So it's never called inside a
     server's handler or signal, or before the question returns, and it
     still comes if the manager is deleted first. The manager also reacts
     to its servers' signals through queued connections, so it never acts
     inside one (the rule from slice 2's review).
   - **Who waits for "ready":** rust-analyzer is asked only once it's
     ready. clangd, qmlls and Godot are asked once started, since they
     answer about the file itself at once. While still loading, the answer
     ends with "(clangd is still reading the project (indexing: 12/80
     (45 %)): what's in files it hasn't read yet may be missing.)".
   - **A crash while a question waits for the start** is tried once more;
     a second crash answers with why, the end of stderr included. A crash
     after the question was asked answers "rust-analyzer crashed", and the
     next question starts it again.
   - **"Content modified"** (rust-analyzer's "the code changed under the
     question") answers StillLoading.
   - **NoServer's text says why**, for the app's fallback: "No language
     server serves .txt files", "clangd isn't installed", "rust-analyzer
     isn't installed (rustup has no rust-analyzer: …)", clangd's missing
     `compile_commands.json` (or `compile_flags.txt`, which clangd also
     reads), Godot without a `project.godot`.
   - **Places outside the project** are shown whole and marked "(outside
     the project)", without their line, as Kognit does: where a Qt header
     is says something, and its text isn't the project's to show.
   - **The sweep is `sweep(since)`**, not `filesChangedSince()`: it runs
     `git ls-files` in the background and tells the servers itself, so
     the window never waits for git. Nothing runs while no server does. A
     folder that isn't a git repository isn't swept.
   - **A changed file open in a server** gets its new text at once
     (`didChange`), so what the server knows of it is never older than the
     disk. Others are told as watched files. Whether clangd and
     rust-analyzer act on watched files (rust-analyzer may want its own
     file watcher, since this client offers no dynamic registration) is
     for their slices.
   - **Godot and qmlls** are in the table, but their details (Godot's
     project check, qmlls's import paths) come with their slices.

   **Added 2026-11-29**, at PlasmaLLM's request:
   `Manager::serverEnded(id, why, stderrTail)`, for the app's log.
   `Server::ended` now carries the same tail (its stderr's last 20 lines,
   `Server::EndedTailLines`). Two new tests (92 in all), passing normally
   and under the address sanitizer, with nothing left running. Four rules
   broken on purpose each made one fail.

   **Added 2026-11-29 for blast_radius's slice 2**:
   - `Manager::definitionPlaces()`, the places of a definition's answer
     rather than its text (`PlacesDone`; the promise is `Done`'s). The
     app's tools are unchanged.
   - **A question no longer goes before a change it was told of:** the
     watched-files notification waited for its 100 ms timer, so a question
     right after `fileChanged()` was answered from the old files. Now
     `askNow` sends what's waiting first.
   - **The tests' runner** deletes what each test let go of with
     `deleteLater()`, and gives killed servers a moment to end before it
     exits. The leak checker had counted them (443 allocations, in 8
     tests, in the committed code too); it now finds none.
   - Two new tests (94 in all); the fake server's `--library PATH` reads
     files outside the project, as a real one reads the language's own.
4. **Real clangd:**
   - `compile_commands.json` (agreed);
   - `.cache/` in `.gitignore` (agreed);
   - a try on PlasmaLLM's own `src/`, measuring memory and how long the
     first index takes;
   - the optional real-clangd test.

   This one needs a full build of the app once, so pick a time when the
   noise doesn't matter.
5. **Real rust-analyzer:**
   - the `--version` check, the settings, and `serverStatus`;
   - a try on Kognit's own workspace, measuring memory, the first load,
     and whether it holds up a `cargo build` meanwhile. It writes only into
     Kognit's `target/`, which git ignores.
   - an optional real test on a tiny Cargo project, skipped when
     rust-analyzer isn't installed.

   Its first load may be loud: pick a quiet-OK time, as for clangd.
6. **qmlls:** the research noted above first, then whatever it supports.
7. **Godot:** the port, and the refusal of another project open.

   **Done 2026-11-30**,
   by PlasmaLLM in Kognit's files, told to Kognit first:
   - What real Godot 4.7.2 does (a headless editor with `--lsp-port`, on
     throwaway projects): before answering `initialize` it sends
     `window/showMessage` ("might not work correctly with other projects
     …") and `gdscript_client/changeWorkspace {path}`, **only when the
     client's folder isn't the one it has open**. For its own project it
     sends neither. The fake sends `changeWorkspace` always, which also
     checks the "same folder" side.
   - `Server::noted()`: a `changeWorkspace` naming another folder (both
     written out in full, links resolved; case ignored on Windows and
     macOS) closes the connection with "Godot has another project open
     (PATH), not this one: open this project in the Godot editor, or close
     the other one". Kognit's `other_project()` in its `lsp.rs` does the
     same.
   - `Manager`: for Godot, a connection that closes or never opens is "no
     server for now", not a fault (`notAnswering()`), so the app answers
     with `code_map` and says why. A port that refuses reads "Godot's
     editor isn't open, or its language server is off (127.0.0.1:6005:
     Connection refused)".
   - A refusal (that, or a port that never opened) isn't counted as a
     crash (Kognit's review): it holds the server Failed for 2 s
     (`Timing::refusedMs`), so the questions waiting for that start get
     the refusal instead of the manager starting it again at once, and a
     question after that tries again. So opening Godot, or this project in
     it, works from the next question, not a minute later. A Godot that
     opens and then doesn't answer is still a crash, so questions don't
     each wait out the start's 30 s.
   - Godot's references come with "(Godot may also list the name where a
     comment mentions it.)".
   - The tool's description names "GDScript (Godot's editor, while it has
     this project open)".
   - Tests: two in `server_test` (another project refused; this one
     through a link answers), one in `manager_test` (away, elsewhere,
     here, and the note on references), and `lsp_tools_test`'s `.gd`
     question now goes to a stand-in Godot with another project open.
   - Tried with real Godot 4.7.2, headless, on a copy of a Godot project's text files
     (339 scripts; no images, so nothing to import): listening after 4 s
     at 1.25 GB, about 2 GB after the questions. `view_radius` from
     line 8680 of the project's test script: its definition, `app_state.gd:268`,
     exact. Its references: 22 in 2 files, the same 22 lines a search
     finds, a comment (`app_state.gd:27396`) among them. Two questions
     took 14 s, then 9 s warm (the files are 30,000 and 54,000 lines). A
     folder Godot doesn't have open and a port with nothing on it both
     got `code_map`'s answer, with the reason.

## The app's side (PlasmaLLM)

In `src/agentsession.cpp` and `src/agenttoolrules.cpp`, next to
`code_map`. No QML, no Settings and no companion-protocol change. DroidACP
shows the calls as ordinary tool cards.

**Done 2026-11-29**, as planned below, with one addition the user agreed
to: **each real server is switched on only once it has been tried with
the app** (slices 4 to 7), in `lspServerOn()` in `src/agentsession.cpp`
(the `tried` set, empty for now). Until then the tools aren't offered for
it, and a question about its files goes to `code_map`, saying the server
"isn't switched on in Plasma LLM yet". A test's stand-in (its
`PLASMALLM_LSP_…` variable set) is always on. So in the user's window the
tools appear only once a slice adds its server to `tried`.

**Switched on 2026-11-30**: clangd, qmlls
and rust-analyzer are in `tried`, and Godot once slice 7 refused an editor
with another project open. A server is offered only
when the chat's project has files in its language (`projectLanguages()`:
`git ls-files`, or a walk outside a repository, kept ten minutes per
folder), and rust-analyzer only with a Cargo.toml; a test's stand-in is
offered whatever the project holds. Decisions 1 and 2 are done:
`CMAKE_EXPORT_COMPILE_COMMANDS` in `CMakeLists.txt`, `/.cache/` in
`.gitignore`. Tried in a test window with the mock agent, not the user's:
- clangd on Plasma LLM: the first answer in about 9.5 s, at 9 % of its
  first index (the header's declaration for a definition); after 90 s
  exact (`projectFolder`: its definition, and 11 references in 4 files
  with `AgentSession::projectFolder` in phoneblast.cpp). **Peak memory
  2.8 GB** during the first index, with `-j=14` on 16 threads, not the
  few hundred MB expected; the index on disk was 2.6 MB when it stopped.
- qmlls on Plasma LLM: answers at once and right within QML
  (`BlastCard`'s file; `marked`'s 3 places), 378 MB. Without its import
  paths it finds no definition for a C++ method (`blastNotAProblem`) or a
  JavaScript function (`Utils.splitMarkdown`): slice 6's research.
- rust-analyzer on a tiny Cargo project: exact, the first answer in 3 s,
  595 MB. Kognit's own workspace is left to slice 5.
- `serverEnded` goes to the app's log: "Language server: rust-analyzer
  crashed. The last it wrote to stderr:" and its lines.
- No cancelled-ids set: `McpServer` forgets a call the agent cancelled, so
  a late reply to it goes nowhere.
- The sweep runs at each turn's end (`turnFinished`), from a second before
  the turn began; `stopAll()` in `prepareToQuit()`; a folder change lets
  go of the old folder's manager.
- Tests: `tests/lsp_tools_test.py` (29 checks, three windows side by side,
  about 50 s because of the 45 s "still reading" wait), the two tools in
  `tests/tools_test.py`'s second and third runs, and `lsp` (`lsp_test`) in
  `tests/run_all.py`.

**The user's switches in Settings (2026-11-30).** Settings → Tools →
"Language servers" has, under the threads choice, a check box for each
server: C++ (clangd), QML (qmlls), Rust (rust-analyzer) and Godot, all on
by default. They're one setting, `lspServersOff` (the switched-off ids,
separated by commas), in main.xml, the window's settings and both
bindings; `AgentSession::setLspServersOff()` keeps the known ids in the
registry's order and, for each kind whose `Lsp::serverOn()` differs, calls
`Lsp::setServerOn()` and `Manager::restartAllServers(id)`, both ways, so
one switched off stops in every folder and one switched back on starts
clean on its next question. The first tab to hear of a change sets it for
the app, as with the threads. The note under the check boxes gives the
memory each takes (about 1 to 2 GB for C++, 3 GB or more for a large Rust
project) and says that on a computer with "less than 8 GB" (as computers
are sold; the code's line is 7 GiB) they're set up to use less. Tests:
`lsp_tools_test` switches rust-analyzer off (the server stops, code_map
answers, "switched off in Settings") and on again (it answers; 3 starts);
`settings_test` unticks Rust's box and applies it (the session hears it)
and finds Tools by searching "rust-analyzer".

### One manager per project folder, not per tab

- Two tabs can be open on one folder, and a tab can switch folders. So the
  app asks for the folder's manager, as `CodeMap::shared(root)` does, and
  doesn't own one per tab. That avoids two clangds fighting over one
  `.cache/clangd/index`.
- *Asked of `src/lsp/`:* `Lsp::Manager::shared(root)` returns a
  `std::shared_ptr<Manager>`. The last holder letting go stops its servers.
- `AgentSession` holds the one for its working folder, and swaps it when the
  folder changes. Closing a tab lets go of it; the app quitting stops
  everything (`stopAll`).
- Same guard as `code_map`: no manager for a chat without a project folder,
  the home folder, or `/`.

### The tools

Two tools, `go_to_definition` and `find_references`, with Kognit's
arguments:
- `path`: from the project folder;
- `line`: 1-based;
- `name`: the word on that line;
- `column`: optional, used in place of `name`.

How they're handled:
- **Group and hint:** both in "read", with `readOnlyHint` true. So the app
  approves them itself, as it does `code_map`, and `tools_test` checks
  that.
- **When they're offered:** only when `available()` isn't empty. The
  description names the languages actually available ("C++ (clangd), Rust
  (rust-analyzer)"), and says to use `code_map` for an overview, or when no
  server serves the file. It also says plainly that the first question in a
  project may answer "still loading, ask again in a minute", above all for
  rust-analyzer, and that asking again is the right thing to do.
- **The instructions:** a sentence goes into `toolInstructions` only when
  both tools are offered. The sentence names no language, since the list
  can change.
- **Answering:** the call goes through `MCP toolCalled`, and the reply comes
  from the `Done` callback with `m_toolServer->reply(callId, …)`, as
  `code_map` replies from its thread.
  - The callback holds a `QPointer` to the server, and a set of cancelled
    call ids (`callCancelled`), so a late answer to a cancelled call is
    dropped.
  - `src/lsp/` is relied on never to call back later than about 60 s (its
    `StillLoading`). The app adds no timer of its own.
- **Status to result:**
  - `Ok`: the text.
  - `StillLoading`: the text, not marked as an error, so the agent asks
    again rather than giving up.
  - `Error`: the text, marked as an error.
  - `NoServer`: the app runs `code_map` with `name` itself, and answers
    "No language server for this file (*why*); `code_map` by name, which
    can mix up things with one name:" followed by its answer. With no
    `name`, only the reason.

**`find_implementations`** (2026-12-01), on Kognit's
`Manager::implementations()` ("Implementations" above):
- **The same arguments, group and hint** as the other two, and the same
  handling (`lspTool`), with `implementations()` in place of
  `references()`.
- **Offered** only when one of the servers offered answers it
  (`ServerKind::answersImplementations`: clangd and rust-analyzer;
  `offersImplementations()`). Its description names only those, and says
  that other files get `code_map`'s "Extended by". In a project of QML
  and GDScript alone it isn't offered: `code_map`'s answer about a name
  lists what extends it anyway, as its description now says.
- **NoServer** (a qmlls or Godot file, a server whose `initialize` doesn't
  list it, or none at all) answers with
  `CodeMap::aboutImplementations`, introduced "No language server answers
  this for this file (*why*), so this is code_map by name, …".
- **The tour and instructions** have a line for it only when it's offered.
- **The diagnostic log** counts its answers with the other two's
  ("N implementations in", "found nothing implementing it there").
- **`lsp_tools_test`** (38 checks, up from 34) asks it in the answers
  window: a trait's impl from the fake server, "nothing implementing it"
  for a function (no error), and a GDScript class, which Godot doesn't
  answer, gets "Extended by" from `code_map`; only the two Rust questions
  reach the server.

### Keeping the index fresh

- `fileChanged(path)` goes to the folder's manager, which then sends
  `didChangeWatchedFiles`. The signal covers the agent's edits that come
  with diffs.
- It misses files changed by a command (`sed`, a generator, a build), as
  TASKLIST item 24 notes. Before each question, `src/lsp/` checks the file
  asked about against the disk, so the file itself is never stale. Other
  files may be stale for clangd until its next reindex.
- *Asked of `src/lsp/`:* a `filesChangedSince(QDateTime)` sweep at a turn's
  end (the files in the folder whose modification time is newer, as
  `git status` would list them). Only if it's cheap enough; otherwise left
  as a known gap.

### For the tests

- *Asked of `src/lsp/`:* a way to point a server at `tests/fake_lsp.py`,
  and a way to have none available, by environment variables:
  - `PLASMALLM_LSP_CLANGD=<command>`, likewise for `RUST_ANALYZER` and
    `QMLLS`, and `PLASMALLM_LSP_GODOT_PORT=<port>`;
  - an empty value meaning "not installed".

  The tests then never depend on what's installed. rustup installs a
  stand-in `rust-analyzer` even when the real one isn't there, so
  `available()` checks `--version` and the tests never go by PATH.
- **`tests/tools_test.py`:**
  - in a run with the fake servers, the two tools are offered, and the
    instructions and descriptions check out;
  - in a run with none available, neither tool is named anywhere;
  - in the asking run, `go_to_definition` is approved without asking.
- **A new `tests/lsp_tools_test.py`,** with the window, the mock agent's
  `tool go_to_definition {…}` lines and the fake server:
  - a definition and references come back as `path:line:column` text;
  - `StillLoading` when the fake is slow;
  - the `code_map` fallback on a file no server serves;
  - a cancelled call's late answer is dropped;
  - a crash is reported, and the server is started again on the next
    call;
  - nothing is left running after the window quits, checked with the
    fake's pid file.
- **The real-clangd test** stays in `src/lsp/`'s own tests, skipped when
  clangd isn't installed.

### Docs

- **README:** the tools under "Agent tools", a layout line for
  `src/lsp/`, and the test paragraphs.
- **TASKLIST item 42:** a pointer here, and ticked when the tools are
  done.
- **`.gitignore`:** `.cache/`, if the user agrees (decision 2).

### Order of work

1. `src/lsp/` with its own tests, against `fake_lsp.py` (from Kognit).
2. The app side, against the same fake, and the tests above (in
   PlasmaLLM).
3. Once decisions 1 and 2 were settled: `compile_commands.json`, then a
   try with real clangd on PlasmaLLM's own `src/`, measuring memory and the
   first index.
4. qmlls, after the research noted above. Then Godot.

Each step ends with `tests/run_all.py` passing, and is committed only when
the user says so.

## Decisions for the user

**Agreed by the user on 2026-11-29: all five, as suggested below**, and
also Kognit's details on the four requests (the full root path, `Done`
firing exactly once, the sweep). It's to be built in slices, a bit each
day, starting only when the user says so.

1. **`compile_commands.json`**: one line in `CMakeLists.txt`
   (`set(CMAKE_EXPORT_COMPILE_COMMANDS ON)`), which makes the build write
   `build/compile_commands.json`. clangd needs it. *Suggested: yes.*
2. **clangd's index in the project folder** (`.cache/clangd/`, tens of
   MB), added to `.gitignore`. clangd has no option to keep it elsewhere.
   *Suggested: yes.*
3. **Starting without asking.** Kognit asks once per project and command,
   because a project's own `kognit.toml` can name any command, and a cloned
   project could run anything that way. Here the programs are built in
   (clangd and qmlls from the system), and no project names one.
   *Suggested: no question. Ask once if a project can ever name its own
   server.*
4. **A Settings switch.** None is needed for safety. One might be wanted
   to keep servers off for memory's sake. *Suggested: none at first.
   Servers start only when asked something, and stop after 10 idle
   minutes.*
5. **CPU.** clangd's first index of PlasmaLLM uses all threads but two,
   for a minute or two; after that it only reindexes what changes.
