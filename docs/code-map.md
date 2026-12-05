# Code map: the plan and the port

TASKLIST item 20. A dictionary of what the project's code defines where and
who uses it, for what a search answers badly: what's unused, a big file's
outline (to find its way in big files and after a compaction with small
reads), and the uses of a name that comments and notes also mention. For
what one search answers, agents are told to search: the answers are about
the same size (2026-11-30, TASKLIST item 51). Ported from
Kognit's source (`crates/kognit-app/src/`), where it is proven:
the same answers, the same tests, in C++ with Qt Core only (`src/codemap/`).

## What the agent gets

One read-only tool, `code_map`, offered to every agent PlasmaLLM runs (as its
other tools are), with the inputs Kognit's has:

| Input | Answers |
|---|---|
| `name` | where a function, type or class is defined (`Owner::name` or `Owner.name` for a method), with its first and last lines (`src/lib.rs:120-188`) and, for at most 5 definitions, its first line of code (its signature), and who uses it: files, lines, the functions it calls |
| `file` | what that file defines (an outline with each definition's first and last lines, `- lines 120-188: fn load`, and how used each thing is), the files it uses code from and those that use it (with `lines`, a page of the outline only) |
| `unused: true` (`under`: a folder) | definitions whose name appears nowhere else, as suspects (never a verdict), and the module files nothing imports |
| nothing | an overview: the files, the most used names |

It matches **names**, not meanings, and says so: two definitions with one
name are counted together. No compiler, no language server: definitions are
found by how a line starts. Between JavaScript/TypeScript modules it follows
`import`/`export` and `require`; Python's imports tie files together too.

## The pieces

| Piece | Kognit file | Lines (with tests) | Tests | Who | Files here |
|---|---|---|---|---|---|
| Outline: definitions by how lines start, 17 languages, **plus QML** (new) | `outline.rs` | 1080 | 6 | TabDesk | `outline.h/.cpp`, `tests/outline_test.cpp` |
| Imports: ES modules, CommonJS, Vue/Svelte `<script>`, Python | `imports.rs` | 1408 | 10 | DroidACP | `imports.h/.cpp`, `tests/imports_test.cpp` |
| Called for you: names a framework or test runner calls | `called_for_you.rs` | 456 | 5 | another project | `calledforyou.h/.cpp`, `tests/calledforyou_test.cpp` |
| Built-ins: the methods a language's own types have (`Array.size`), read from Godot 4.7.2, Python 3.14 and Node 26 (`gen_tables.py`); C++/Qt, Kotlin/Java, C# by hand. Not in Kognit | | | 2 | another project | `builtins.h/.cpp`, `tests/builtins_test.cpp` |
| The map: uses, reports, the cache, the file walk | `codemap.rs` (+ `workspace.rs`'s `walk_files`) | 3243 | 18 | PlasmaLLM (lead) | `codemap.h/.cpp`, `tests/codemap_test.cpp` |
| The `code_map` tool, wiring, docs | `doc_tools.rs` (`code_map`) | | | lead | `src/agentsession.cpp`, README |

The headers in `src/codemap/` are the agreed shapes between the pieces. The
map uses only what the headers declare. All four pieces were ported on
2026-11-28, each with all of its Kognit tests (41 tests with QML's and the
destructor's, `build/bin/codemap_test`), and the outline was checked line for
line against Kognit's own on 5,219 real files and 36,000 made-up ones.

## Rules for the port

- **Your files only.** Write only the files of your piece (the table). Need a
  header changed (a field, a function)? Make the change in your own header
  if it is yours, and tell the lead in a note, since the map uses it; for
  another piece's header, ask the lead.
- **The same behaviour as Kognit.** Port the logic as it is, with its
  comments (they say why), and **all** of the piece's `#[test]`s with the
  same inputs and the same expected results, one `TEST` per Rust test
  (`tests/check.h`; give your structs an `operator<<(QDebug, …)` in the test
  file so failures print). Where C++ makes something differ, say so in a
  comment and in your note.
- **Qt Core only**, C++17, no exceptions (`-fno-exceptions`). The app's strict
  flags apply (no implicit `const char*` → `QString`): `using namespace
  Qt::StringLiterals;` and `u"…"_s`, `QLatin1StringView` / `QStringView` where
  it saves copies. Rust's byte offsets are UTF-8; here strings are UTF-16
  `QString`, so index by `QChar` and keep line numbers 1-based.
- **Comments say why, briefly, in plain English** (as in the rest of
  PlasmaLLM). File-level comment on top, like the headers'.
- **Build and test only the piece's own program**, two threads at most, in a
  build folder of your own (the folder name is yours to pick):

  ```sh
  cd plasmaLLM
  cmake -S src/codemap -B /tmp/codemap-outline
  cmake --build /tmp/codemap-outline --target codemap_outline_test -j2
  /tmp/codemap-outline/codemap_outline_test          # or: … _test markdown
  ```

  (`codemap_imports_test`, `codemap_calledforyou_test` likewise.) It compiles
  only your piece, so the others being half written doesn't matter. Don't
  build the app (`build/`) or run its test suites: the lead does that when
  merging.
- **Don't commit**, don't touch the app, and don't restart it. When the piece
  is done (or you're stuck), leave the lead a note (`note_send` to
  `plasmaLLM`): the test count, what differs from Kognit, open questions.

## QML in the outline (new, not in Kognit)

Half of PlasmaLLM is QML, and Kognit doesn't read it. Add it to the outline
as one more kind (`.qml`, comment `//`), in Kognit's style (by how a line
starts, nesting by indentation as in Python):

- `function name(…)` → `function name`
- `signal name(…)` / `signal name` → `signal name`
- `property type name`, with `readonly`, `required`, `default` in front, and
  `property alias name` → `property name`
- `component Name: Base {` (an inline component) → `component Name`
- `enum Name {` → `enum Name`
- an object with an id: the `id: name` line → `id name` (the object a file
  refers to by that name), at the object's depth

Leave out bindings (`width: 100`), signal handlers (`onClicked:`) and
objects without an id. Add tests for these in `outline_test.cpp` (from
PlasmaLLM's own QML, e.g. `package/contents/ui/TodoRow.qml`). The map then
treats a `.qml` file as defining a type named after the file (`TodoRow.qml`
→ `TodoRow`), which is the lead's part.

## QML in the map (new, not in Kognit)

- A `.qml` file is a type named after the file, defined at its root
  object's line (`TodoRow.qml` → `TodoRow`). Another file uses it by
  writing its name (`TodoRow {`), or its path (`"ConfigAgents.qml"`).
- What the file defines (functions, signals, properties) belongs to that
  type: other files use it only if they name the type. Unlike the
  C-family languages, there is no `todoRow` variant, since QML holds an
  object by an id of any name.
- A function is called both ways, `placeRows()` and `list.placeRows()`.
- An id is the file's own: only uses in its file count. The overview
  doesn't rank ids.
- `onReported:` is a use of the signal `reported`, and `onTextChanged:` one
  of the property `text`.
- Not suspects: `function onX()` (a handler in `Connections {}`, called by
  Qt), and `cfg_` properties (Plasma's settings dialog fills them by name).
- A script QML imports with `import "utils.js" as Utils` is reached
  through that name: its top-level functions are called as `Utils.f()`.

## Not in Kognit either

Found by checking the map on the helpers' own projects: DroidACP (Kotlin),
a Godot project (GDScript, Python) and PlasmaLLM (C++, QML).

The map:
- **Uses count only between languages that work together**: the same
  family (C and C++; JavaScript and TypeScript; Kotlin and Java; C# and
  VB), QML with C++, JavaScript, Python and Rust, Swift with C, PHP with
  JavaScript, GDScript with C#. Files that aren't code (a scene, a page,
  Markdown, TOML) may name anything. In a Godot project, a JavaScript `get` had been
  credited with 3,526 GDScript and Python `.get()` calls.
- **Maybe-calls**: a method is looked for only in files that name its type,
  but Kotlin infers types (`controller.sendPrompt(…)` with no
  `AgentController` in the file). Calls written its way in other files are
  listed apart as "Maybe…", and a method with only those is "Not called in
  any file that names its type", never "Not called anywhere".
- **A function handed on by name** is a use: Kotlin's `::shortFolder`
  and `AgentService::wanted`, C++'s `connect(x, &Foo::changed, …)`.
- **A function inside a function** (Python, Rust, Kotlin, Java, Swift, C#,
  Go) is that function's own, like a QML id; and a function's body ends
  where its indentation does, so a nested one's calls aren't the outer's.
- **Tests:** Gradle's `src/androidTest/` is a test folder, and a class in a
  test folder or named `…Test`/`…Tests` is a test.
- **Not suspects:** C++ destructors (`~Foo`), and a Kotlin companion object,
  whose members belong to its class (`Updater.takeUpdatingTo(…)`).
- **Hints:** a Python method of a class built on one from outside the
  project stays a suspect, with "(may override a method of
  SimpleHTTPRequestHandler, which isn't defined here)".
- **Python scripts** with a `#!` line or a `__main__` guard aren't listed as
  files nothing imports.
- `3rdparty/` and `thirdparty/` are third-party code. Names of one or two
  letters aren't ranked in the overview. A GDScript script's variables and
  constants belong to it, as its functions do.
- A use's place says "outside any function", not "at the top".
- **A method named like the language's own** (`size`, `has`, from
  builtins.h) says so in its `name` answer ("many of the calls below may be
  of those"), and isn't ranked in the overview.
- **Godot's callbacks** are the engine's real virtual methods, for the
  classes the script extends and their ancestors (all 1,036 engine classes,
  from its API), Object's script callbacks, and `_on_*` handlers; not every
  `_` name, as Kognit took them. So a project's own `_save` is counted like
  the rest.
- **Comments:** in the languages that write `//` and `/* … */`, block
  comments (KDoc, Javadoc) are prose, not code, and quoted strings are
  stepped over, so `"//"` and `"https://…"` cut no line short.
- **A use after another type's name** isn't one: `Base64.decode(…)` is
  Base64's, even in a file that names the project's own decoder, and
  `Themes.PREVIEWS` isn't SceneView's. That's when the name in front
  starts with a capital and has small letters, isn't one of the
  definition's owners, and is either not the project's or the owner of
  another definition of that name. (`JSON.parse`, an enum's `CLAUDE.label`
  and `Self::x` are left alone.)
- **Packages:** on `import`, `package` and `using` lines, the parts before
  a `.` name packages, not anything defined here.
- **Kotlin extension properties** (`val ChatState.activity`) are used only
  after a `.`: not a parameter or another class's field of that name.
- **GDScript variables and constants** are never called (a Callable in one
  is called with `.call()`), so `map(…)` is Array's, not `var map`'s.
- **Generated files:** a comment in the first ten lines that says
  "generated" and "do not edit" (or `@generated`) makes the file generated
  code, as Go's `// Code generated … DO NOT EDIT.` does.
- **Annotations:** `@export var` is "set by the scene or the editor",
  another annotated variable "a framework may set or read it". `@onready`,
  `@Volatile` and `@Transient` reach nothing. A line above that has code of
  its own (`@export var font` above `@onready var label`) isn't the next
  line's annotation.
- **Scripts run by hand:** a script whose file name a Markdown file
  mentions (`python3 tools/live_cells.py`) isn't listed as a file nothing
  imports.
- **Only the project's own folder:** links (symlinks) aren't followed, and
  a chat with no project folder gets no map, rather than one of the home
  folder with every project in it.

From the agents' first use of the tool on their own projects (the same night):
- **Strings:** a word in a string that holds a space (a sentence: "refused
  when chosen (%s)") is no use at all, and a string that is just a name
  (`"player"`, `&"on"`, a `res://` path) names it without calling it. Code
  inside `${…}`, Swift's `\(…)` and a Python f-string's `{…}` is still
  code. Python's, GDScript's and Kotlin's `"""` strings span lines, and a
  `#` in a GDScript or Python string is no comment. (`var on` in a Godot project went
  from 1,843 uses to 214.)
- **Declared types:** `var start: StartScreen`, `controller:
  AgentController`, `x := Foo.new()`, `val x = Foo(…)` and Python's `x =
  Foo(…)` say whose method `start.open()` is, in GDScript, Kotlin, Swift,
  TypeScript, Python and Rust. One declared inside a function counts only
  there (DroidACP's `people: List<…>` parameter had made another
  function's `val people = PixelPeople.default` a List); a name declared
  there with two types, or with none written, has none there. `Variant`,
  `Any` and `Object` say nothing; and in GDScript and Python only the
  project's own types count, since `var scene: Control` may hold one of
  the project's scripts. (StartScreen.open's calls in a Godot project's main.gd went
  from 48 to the real 2.)
- **On what a type's call gave back:** `Toast.makeText(…).show()` is the
  library's `show`, unless the definition extends a library type.
- **A method of the same name in the file:** `reload()` inside `object
  Apps`, which has its own `reload`, is that one, and such a file's other
  calls aren't maybes for another type's. Another definition's line is
  never listed as a use, and a call on the line of a definition of the same
  name (`override fun stop() = controller.stop()`) still is.
- **GDScript overrides:** a function a script shares with a project script
  it extends overrides it, as GDScript writes no `override`; so does a
  function of an inner class that extends one (a probe's `class Counted
  extends Builder:`), since the base's own calls reach it. A `class_name`
  is also reached by its file's path (`preload(".../scene_script.gd")`).
- **Kotlin:** `override` among a data class's parameters makes no override
  of the class; `initialize` is a constructor only in Ruby (and `New` in
  Visual Basic, `constructor` in JavaScript); a member extension (`fun
  CoroutineScope.eventsOf()` inside a class) is called on its receiver's
  type too.
- **Answers:** a file's outline counts the maybes ("0 uses, 1 maybe") and
  lists the files they are in; it comes 250 rows at a time, with `lines`
  for a part. A companion object's row says whose it is, a function inside
  a function says which, import lines are "in the imports", and a method
  asked for by its type (`StartScreen.open`) says how many share its name.

The outline (all checked against Kognit's on the same 5,251 files: only
these rows changed):
- C++: a method whose line ends with qualifiers (`) const`, `override`,
  `noexcept`) and has its brace on the next line, and a pointer or
  reference return type written against the name (`PhoneHost
  *AgentSession::phoneHost() const`), are definitions: Kognit missed both,
  so in Qt's style it missed every const method.
- C++: a line that starts with an operator (`<< QString()`, a constructor's
  `: QObject(parent)`, ` * ` in a block comment) isn't a definition, nor a
  call ending in a lambda (`std::stable_sort(…, [](…) {`), nor a call chain
  (`globalInstance()->start(…{`), nor a `std::` name. A destructor in its
  class (`~Item() {`) is.
- C++: a forward declaration (`class QObject;`, `friend class X;`, `enum
  class Group;`) isn't a definition; `struct Size { int w; };` still is.
- C, C++, Java and C# (for blast_radius, 2026-11-29, since a definition the
  outline misses would look removed): a comment after the `)` (`void
  Server::a(int x) // why`), parameters wrapped onto the lines below (read
  as one line, up to 8, as a signature is), and a body on the same line
  (`int c() const { return 0; }`, a constructor's `Item(int a) : m_a(a)
  {}`) are definitions. A wrapped call or declaration (ending in `;`) and a
  call ending in a lambda on one line still aren't. On PlasmaLLM, Kognit,
  DroidACP, tabLauncher and a Godot project this found 103 more definitions, all real
  (most are qmltermwidget's one-line methods), and lost none.
- Lines that start inside a multi-line string aren't read as code: C++'s
  raw strings (`R"x(…)x"`), Python's `"""`/`'''` (which also stopped a
  docstring's indent from doubling every depth below it), and JavaScript's
  and TypeScript's template literals, where `${…}` is still code. A string
  that never closes is taken for a misreading.
- GDScript: top-level `const`, `var`, `static var`, and `@export`/`@onready`
  variables, and those of an inner class (`class Front:`), but not a
  function's locals.
- Kotlin: `fun interface Name` is an interface its methods nest under; an
  extension's receiver loses its `?` and type arguments (`fun
  JsonElement?.pretty()` is `fun JsonElement.pretty`, `fun <T>
  List<T>.second()` is `fun List.second`), and type parameters may nest
  (`<T : Comparable<T>>`); `companion object` is a row (`object Companion`,
  or its own name), so its members nest under it and belong to its class;
  top-level `val`/`var`/`const val` are definitions (as `val X`), behind
  modifiers and annotations; and annotations before `fun` on the same line
  (`@Synchronized fun`) are skipped; ``fun `a long name`()`` and
  `typealias Handler` are definitions.

## Known weak spots

- **Names, not meanings:** `text:` in a `Text {}` inside `Row.qml` counts
  as a use of Row's `text` property, and a project method named like a
  language's own (`size`, `has`, `get`) still gets the language's calls
  counted, with a warning.
- `super.onCreate(…)` counts as a call of the project's `onCreate`.
- A string that is just a name still counts as naming it (on purpose:
  names built at run time are written that way), so a definition named
  only like that isn't a suspect. In a test's file it's no use, only
  that (see below).
- A C++ function declared but never called isn't a suspect: its
  declaration keeps it off the list, since an override says `override`
  only there, and Qt calls it.
- Declared types: a function runs to the next definition no deeper, and
  a lambda's parameter (`{ people -> … }`) or a cast (`as? JsonObject`)
  gives no type.
- Not yet: a one-line C++ template definition (`template <typename T>
  class W {`), and operator overloads. (Rust's `r#"…"#` is read since
  2026-11-30: see "Where a definition ends".)
- Where a definition ends: a JavaScript regular expression with a lone
  brace (`/[}]/`) can end a function early, and code written at the start
  of a line inside a string (a test's fixture) is read as definitions, so
  the one holding it ends before them.

## Added for blast_radius (not in Kognit)

docs/blast-radius.md compares the map from a turn's start with the one
from its end, so the map tells a little more (from Kognit,
2026-11-29, agreed with the lead):

- each `Definition`'s `function`, `fileLocal`, `owners` and `signature`
  (from its name to the `)` closing its first `(`, over at most 8 lines);
- `files()`, `text(rel)` and `usedByFiles(rel)`;
- `writtenAt(name)`: where a name is written in code, even once nothing
  defines it, with the function each line is in;
- `importsOf(rel)`: each import with its line and the file it leads to,
  JavaScript's, Python's, quoted C and C++ includes, and QML's imports of
  a file or folder, and the paths a Godot script, scene or project.godot
  loads (`preload("res://enemy.gd")`, a scene's `path="res://…"`; `res://`
  from the nearest project.godot above), and the source files a
  CMakeLists.txt lists. The include, QML, Godot and CMake readers
  (`imports.h`) are used for this only, not for counting, so the map's
  other answers are unchanged: a CMakeLists.txt is read (`files()`,
  `text()`, `reads()`), but its words count as no use of anything.
- `Written::named` (slice 4): the name is only in a string that holds
  nothing else on that line (`"AMBER"`). The reader marks it `Follow::Named`,
  which counts as `Other` everywhere else, so counting is unchanged.
- `Written::declares` (item 51): a C or C++ declaration (`void load(int
  x);`), which `call` reads as a call still, so blast_radius can compare
  its parameters with the definition's. It used to tell them apart itself.
- `reads(rel)` and `readable(rel, bytes)` (slice 4): `build()`'s reading
  rules (a code file, at most 8 MiB, UTF-8, not minified) for files that
  come from git, not the disk. `Data::read` now uses the same two helpers.
- `docs()` and `docText(rel)` (2026-11-30): the project's Markdown, kept
  as read (up to 16 MiB of it), for the docs that still name what a turn
  removed. It was read before only for the scripts it names. `readsDoc`
  and `readableDoc` are the same rules for a doc from git. A doc counts as
  no file of the map: `files()` and the answers are as they were.

## Worktrees (not in Kognit, 2026-11-30)

The app reads the map of the worktree the agent works in (docs/worktrees.md).
`aboutName(name, notFound)` adds `notFound` to an answer that found no
definition of that name, or none of that owner's. The app passes the
project's other worktrees there (`Git::otherWorktrees`), so "No definition
named …" says where else it may be, without another map being built.

## Where a definition ends (not in Kognit, 2026-11-30)

The outline sees where a definition starts. Its answers now give the last
line too, so an agent can Read just that range: "fn grow (of Tree) is
defined at src/lib.rs:10-12" for `name`, and "- lines 10-12: fn grow (2
uses)" in a file's outline ("- line 25:" for one that takes one line). The
unused report is as it was. Why: in one agent's evening on a Godot project, Edit failed 7 times on
big files read in slices with `sed`; Claude Code lets an agent edit only a
file it read with its own Read, which a Read of a range is.

`Ends` (codemap.cpp) reads a file for it when asked, not when the map is
built: a file is lexed once (comments blanked, strings marked, as the
counting does), then for each definition:
- **Braces** (the languages whose comments start `//`): the `}` closing
  the first `{` outside brackets. A `;` before any ends a declaration. A
  header goes on over lines while its brackets are open, or the next line
  carries it on (a body's `{` on its own line, a C++ initializer list's
  `:`, Rust's `where`, a line ending `=`, `,` or `=>`); comment and `#if`
  lines inside it are passed over. Otherwise it's one line (`type Celsius
  float64`, `fun f() = 1`, a QML property). A `,` ends an enum's value,
  unless a `:` came first (`class A : public B,`). Brackets in a
  character (`'('`) don't count, nor, in C or C++ after `) :`, an
  initializer's `b{2}`.
- **Python and GDScript:** the last line indented deeper than the
  definition's first, after its header; a line that starts inside a
  string (a docstring's dedented lines) is in it.
- **Ruby, Lua, Elixir, Julia, Crystal:** the `end` back at its
  indentation, or its last line deeper when there's none (`def x = 5`).
- **The rest, and a misreading** (a `}` it never opened, or braces that
  run past the next definition no deeper than it, as an `#ifdef` with two
  `{` and one `}` does): the line before that next definition, less the
  blank lines, comments and attributes above it. A C++ namespace and a QML
  file's own type may run past it: their contents are at their depth.

The lexer learned two things for it, which the counting gets too: raw
strings (Rust's `r#"…"#` and `br"…"`, C++'s `R"x(…)x"` and `uR"(…)"`),
and Rust's plain strings running over lines. Before, a raw string full of
JSON, or a Rust string holding a fixture, was read as code.

Checked on Plasma LLM (2,556 C++ definitions and 1,045 headers' among
them), Kognit (2,382 Rust) and a Godot project (7,349 GDScript): by an end line's look,
2 were wrong, both in Kognit's tests, whose fixtures write code at the
start of a line inside a string. A sample read by hand was right. On the Godot
project's 54,000-line test script, the outline takes about 100 ms longer (700 ms in
a debug build). `a_definition_says_where_it_ends` has a file for each
kind. Each of its 18 rules broken on purpose made a test fail
(`~/.config/plasmallm/tools/break-rules.py`); two needed a case added
first: a C++ enum's last value (`Blue,` before `};`), and `'}'` in a
function's body.

Under ASan and UBSan, the tests and the outlines of all three projects ran
clean.

## What extends a type (not in Kognit, 2026-11-30)

find_implementations asks a language server (docs/lsp-tools.md,
"Implementations"). Where none answers it (GDScript, QML, or no clangd
or rust-analyzer), the app answers with
`CodeMap::aboutImplementations(name)`, which goes by name. Its answer:

- where the name is defined (the `name` answer's lines);
- **"Extended by (by name):"** for a type: what names it as a base, then
  what extends those in turn, marked "(through Circle)". Those extending
  it directly come first, each step by file and line, at most 30:
  - a class, struct, trait or interface whose header names it after a
    `:`, `extends`, `implements` or `with`, over at most 4 lines up to
    its `{`, without comments. Type parameters and a primary
    constructor's brackets right after the name are stepped over
    (Kotlin's `class Cage(val pet: Animal)` doesn't extend Animal). A
    `where` stops it. A base counts by its last part (`ns::Shape`), not
    as a qualifier (`Shape::Part`) or a type argument (`QList<Shape>`);
  - Python's `class User(base.Model):`;
  - Rust's `impl Drawable for Dot`, also with the impl's own `<T>`;
  - a GDScript script's `extends Enemy` or `extends "res://enemy.gd"`
    (the line after its `class_name` too), and an inner class's
    `class Ghost extends Enemy:`, or its `extends` on the next line;
  - a QML file built on it: `Base {` as its root.
- **"Overridden by (by name, in what extends its type):"** for a method:
  the functions of the same name in those types (their owners), or at
  the top of the scripts that extend a GDScript script.
- Or "Nothing in the files read extends or overrides it, by name."

Only languages that work together count (`languageFriends`): a Python
`class Page(View)` doesn't extend TypeScript's `View`. The `name`
answer has the same lines after where the name is defined, when there
are any.

**What it can't see:** a method only declared, such as C++'s pure
virtual `virtual double area() const = 0;`, isn't in the map, so its
overrides aren't found by name (clangd finds them). Go's interfaces,
which nothing names, aren't found either.

**Checked:**
- On real code (2026-11-30), it gave the same list as grep: Kognit's
  `ToolExecutor` and `Provider` (2 impls each, and `execute`'s 2
  overrides), and two of a Godot project's base scripts (3 scripts extending
  each). On a small C++ project it gave the same subclasses as clangd.
- Each question takes 6 ms on Kognit and about 70 ms on a Godot project, both in a
  debug build.
- `what_extends_a_type_or_overrides_a_method_is_found_by_name` has a
  file for each language and each case left out. Each of its 14 rules
  broken on purpose made a test fail
  (`~/.config/plasmallm/tools/break-rules.py`), and the order rule
  (direct ones first) only once it was broken as the bug would be (the
  depth left out of the sort): breadth-first already finds them in that
  order.

## A definition's first line (not in Kognit, 2026-12-01)

The `name` answer gives each definition's first line of code under where
it's defined, so an agent can often decide without opening the file:

```
fn grow (of Tree) is defined at src/lib.rs:6-8
  pub fn grow(&mut self, by: u32) -> u32 {
```

- It's the line the definition starts on, as written, indented two spaces:
  its comments left out (as the lexer blanks them, so `/* unit */` too),
  each run of spaces made one, cut at 120 characters with "…".
- While a `(` or `[` is open, the next lines are joined to it (at most 8,
  comment lines passed over; brackets in a string or a character, `"("`
  or `'('`, don't count), so a signature over several lines reads as
  one: `fn running(root: &Path, language_id: &str, …) -> Option<…> {`.
  Alone, its first line is often only `fn running(` or `async fn
  stream(`: formatters such as rustfmt spread out the long signatures,
  the very ones whose parameters an agent wants to see.
- A function's body on the same line is left out, all but its `{`: `int
  size() const { return n; }` shows as `int size() const {`. A type's
  braces stay (`pub struct P { x: f32 }`, an enum's values).
- In C and C++, a function written `Shelf::label(` at a line's start gets
  the return type from the line above (`QString` alone on its line), but
  not a label (`public:`) or a macro (`Q_OBJECT`).
- It's left out when its only words are the keyword, the name and words
  like `pub`, `export`, `static` or `async` (`class Shape {`, `def
  load():`, `Red,`, `pub struct Dialog {`): the line above says as much.
- Only for a name with at most 5 definitions (`MaxFirstLines`). One
  defined in more places is asked again as `Owner::name`, which has it.
- Not in a file's outline, where it would about double a big file's
  answer (the outline is for finding the lines to read), nor in
  find_implementations' answer, nor in the unused report.

`Ends` already reads the file for where definitions end, so the line costs
no extra read. On 300 names picked at random from each of Plasma LLM,
Kognit and a Godot project (2026-12-01), 61-94% of the answers got a line. They grew
by a median of 39-45 bytes (about 10-11 tokens), +7.1% to +9.3% overall;
the most added to one answer was 348 bytes. A sample
read by hand was right.

`a_name_answer_gives_each_definitions_first_line` has a case for each
rule. Each of its 29 rules broken on purpose made a test fail
(`~/.config/plasmallm/tools/break-rules.py`). A 30th, no space where
lines are joined, turned out to be done again by the clean-up after
a blanked comment, so its own code was removed. Under ASan and UBSan, the tests and
those answers on Plasma LLM and Kognit ran clean.

## A search's short answer (not in Kognit, TASKLIST item 56, 2026-12-01)

Agents rarely ask code_map themselves (after the "two or more searches"
wording: 1 call against 457 searches, 64 of them for a name the map
knew). So when an agent searches a second time for a name the map
defines, PlasmaLLM sends it the map's short answer in the running turn,
at most once per name per chat (the app's side). The
code map gives three things:

- `static QString CodeMap::searchedName(const QString &pattern)`: the
  code name a search pattern asks for, or empty. A plain identifier,
  `\bname\b`, `\<name\>`, `^name$`, `Owner::name`, `Owner.name` (or `Owner\.name`),
  and the usual shapes of looking for one: `fn name`, `def name`, `func
  name`, `class name`, `name\(`. A bare name has at least 3 characters
  (`id` is no search for a definition), one with its owner may be
  shorter (`KognitApp::ui`). Not an alternation, a wildcard or anything
  else. The app strips `-w`, `-F` and the quotes first.
- `bool CodeMap::defines(const QString &name) const`: a hash lookup, safe
  on the window's thread.
- `NameBrief CodeMap::briefAboutName(const QString &name) const`: `{ text,
  defs (rel, first and last line), usedIn (files) }`. The text is one or two lines,
  about 200 bytes: "`saveStore` (def) is defined at
  tests/mock_agent.py:96-120 and used 4 times in 2 files: a.py, b.py (by
  name). code_map name=saveStore gives the rest." Several definitions: "defined
  3 times: a.rs:10-12, b.rs:20, c.rs:5". At most 5 places, then "and N
  more"; none: "used nowhere else", or "never called but named in 1
  file" for a function handed over by name. It counts as `aboutName`
  does (an import is no use), so off the window's thread: 8-51 ms on
  Kognit in a debug build, against 4-10 µs for `defines`. Each of its
  18 rules broken on purpose made a test fail
  (`~/.config/plasmallm/tools/break-rules.py`).

Whether an answer was right, counted by the app: *followed* (a Read
whose range overlaps a named place), *searched anyway* (weak: the agent
may want the name's string uses, which the map leaves out), *checked* (a
language server agrees on the definition), and *the search agrees*: the
search's own hits, at once and in every language. Its hits include a
named definition, or they fall in code files the map reads but didn't
list: "the search found more", not "wrong", since grep also hits
comments and strings.

## Fixed after item 51's run on Plasma LLM's own code (not in Kognit)

We asked the code map what a search answers badly, on
Plasma LLM's own code, and checked each answer against `git grep`
(2026-11-30). It found five gaps (Kognit fixed them):

- **A C++ class's Q_PROPERTYs, signals and enum values are definitions**
  (`cppMembers`, read from the class's and the enum's braces; not in the
  outline, which the Viewer shows): `Q_PROPERTY replaying (of
  AgentSession)`, read from QML as `session.replaying`; `signal
  replayingChanged`, under `signals:` or `Q_SIGNAL`, emitted in C++ and
  handled in QML as `onReplayingChanged`; `enumerator AuthRequired (of
  Status)`, an enum's value, owned by its enum and its class (`enum
  class` too at the top). In C++ a property's name counts only in a
  string (`property("replaying")`): the bare word there is a parameter
  (`setReplaying(bool replaying)`) or a variable. A signal's uses are
  emits and handlers, so it says "uses", not "calls", and lists no calls
  of its own. `code_map name: replaying` gave "No definition named";
  now it gives the 6 QML reads. `unused` lists 4 more on Plasma LLM,
  Q_PROPERTYs nothing reads (`agentVersion`, `supportsEmbeddedContext`,
  `canLoadSessions`, `moving`); no enum value or signal.
- **A handler written as a function** (`function onReplayingChanged()` in
  a `Connections`) is a use of its signal. It was passed over, as a
  definition's own name is. Only a handler's name (`on` and a capital)
  counts so: a GDScript script's file name is its class's alias too, and
  a `var party` is no use of `Party`.
- **A C or C++ declaration is no call** (`Follow::Declared`, from
  `declaresAt`, which blast_radius had): a type written before the name,
  `void load(int x);`, or a variable made in place, `QFile file(path);`.
  It counts as no use, but keeps the name off the unused list.
  `blastNotAProblem` went from "3 calls in 3 files" to 2. On the way, a
  call through a pointer (`session->load(`, whose `>` read like a
  template's), a line going on from the one above (`&& valid(t)`),
  `stream >> read(x)` and a `#define`'s body are calls again; blast_radius
  read those as declarations too, outside functions.
- **A test's strings are its data** (`isTestFile`: a tests folder, or
  `test_x.py`, `x_test.cpp`, `x.test.ts`, `TreeTest.kt`): code for a code
  reader to read, a message's keys. A name only there is no use, but stays
  off the unused list. Not GDScript's, JavaScript's or QML's, whose tests
  call and connect by name (`call("_test_x")`, `connect("hit", …)`).
  `MessageDelegate` went from 3 uses in 2 files to its 1 real one.
- **A `lines` page leaves out the file's lists** (what it uses, what uses
  it), which came with the first page: a page of 13 rows was 90 lines.

On Plasma LLM's code, the map takes about 105 ms instead of 95. Kognit's
and the Godot project's answers are unchanged; DroidACP's changed in 25 rows, by its
tests' strings. blast_radius found nothing new in the last 150 commits of
Plasma LLM, a Godot project and Kognit, and the ten deliberate breaks come out as
before.

## Afterwards (the lead, unless someone has room)

1. Done: the `code_map` tool in PlasmaLLM, offered to every agent, and a
   line in the instructions the agents get: use it before a round of
   searches. Built on a worker thread, kept per folder (four folders).
2. An outline in the Viewer: the open file's definitions, a click goes to
   the line (TASKLIST item 20, step 2).
3. Checked on real projects: PlasmaLLM (C++/QML), DroidACP and tabLauncher
   (Kotlin), a Godot project (GDScript): what it misses or gets wrong goes back here.
4. Ideas for making it more useful to agents, from the agents who use it.
