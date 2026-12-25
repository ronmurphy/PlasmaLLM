# run_tests: run a project's tests and say what changed

TASKLIST item 77. **The first version is built** (slices 1 and 2 below,
2026-12-25): the module by Kognit, which has a `run_tests` of its own, and
the app's side here.

## Why

Over 14 days, agents here ran tests about 2,500 times and waited about 21
hours for them. In 6 of 7 runs they cut the output by hand (`tail`,
`grep`), guessing which part mattered. What they can't see that way:

- whether a failure is new, or was there before their change;
- that a test was skipped, or that nothing ran at all;
- that another tab is running its tests at the same moment.

It saves steps, waiting and wrong conclusions. It won't save many tokens:
a run's output is already short (about 600 to 1,100 characters).

## What Kognit already has

`crates/kognit-app/src/testrun.rs` (about 690 lines, and 470 of tests) and
`parse_cargo_test` in `shell.rs` (about 100). In Rust, so it's ported, as
the code map was:

- **Ported:** reading the output of cargo, pytest, Jest, Vitest, Node, Go,
  TAP and home-made runners (`FAIL name`), with each failure's place and
  reason; the end of the log when nothing can be read; `watch` and `show`
  lines; the time limit; and its tests' samples.
- **New here:** what changed since the last run, going on in the background
  and waking the agent, one approval per project, taking turns, JUnit XML
  (Gradle's text isn't among what it reads).

**What it taught:** every call there shows an approval card, while the same
command in the agent's own shell is often allowed already, so the shell is
the easier way. That's Kognit's explanation, not a measured one: too few of
the kept chats had the tool to count. So here: one approval at setup, then
no card for each run.

## What the agent gets

```
2 of 49 failed, 1 skipped, in 225 s. Last run: 12 min ago, at 98c711b.
Newly failing:
  looks > tests/looks_test.py:61 > expected 1 reminder, got 0
Already failing last time:
  tabs > tests/tabs_test.py:140 > timed out
Fixed since then: steer
Skipped: pdf (needs the sample files)
Changed since the last run: src/agentlooks.cpp, src/agentsession.cpp
Full output: ~/.cache/plasmallm/tests/…
```

- **A failure first, with its file and line**, and a few lines of its
  output. The passes are only counted.
- **Skipped tests are always named.** "All passed" is said only when
  nothing was skipped and at least one test ran.
- **"Fixed" means it ran and passed this time.** A failure that's gone from
  the output without that is "no longer failing", since it may have been
  renamed or removed. A name the last run didn't have is "(new test)". A
  run of named tests changes only what's known about those.
- **When it can't read the results**, it says so, and gives the exit code
  and the last lines. It never guesses a pass.

## The tools

**`run_tests`** (group "seen": the user sees the run and can stop it)

- `only`: names of tests to run; without it, all of them.
- `last`: give the last result again, without running anything.
- `stop`: stop this tab's run.

A run that ends within about 20 seconds answers at once (the middle run
takes 7 to 57 s, depending on the project). A longer one answers "still
running": the agent carries on or ends its turn, and the app sends it the
result, without replacing a wake it asked for. The result goes into the
turn that runs, for an agent that can take a message while it works
(Claude); else it starts a turn of its own.

A tab has one run at a time: asked again for the same one, it waits a little
more; for another, it's told how far the first is. The user stopping the
agent's turn ends a run started in it, and so does another chat opened in
the tab. When the user stops the run itself, with the card's Stop, the agent
is told so.

**`test_setup`** (group "seen", as the app itself asks the user)

- `command`: what runs the tests, as a program and its arguments.
- `only_arguments`: the program's arguments instead, for named tests, with
  `{names}` where the names go: alone, it becomes one argument per name;
  inside a longer one (`--tests={names}`), that argument is repeated.
- `build`: optional, run first; its errors are reported as a failed
  build, not as failed tests.
- `prepare`, `prepare_when`: for `since` (below), what a new copy of a commit
  needs before its build, and the files whose change makes it run again.
- `folder`: a folder inside the project to run in, when its repository is
  there; that repository's worktrees then share the command.
- `results`: how to read them (below).
- `watch`, `show`: lines of the output that always mean a problem, and
  lines to show after every run (from Kognit).
- `timeout`: ten minutes unless set, an hour at most.
- `remove`: forget the command. With no arguments: say what is set up.

Only what's given changes.

Without a setup, `run_tests` says so and the agent proposes the command: it
knows the project. (Kognit's detection of the usual ones can come later.)

## Reading the results

1. **Kognit's readers**: cargo's text exactly (every "test result:" line
   added up, a test binary each), and the marks test runners share.
2. **A line per test**, `ok NAME` / `FAIL NAME` / `skip NAME`, which two of
   the user's projects print. The indented lines next to a `FAIL` belong
   to it: before it in our C++ tests (`failed at FILE:LINE: …`), after it
   in the runners.
3. **JUnit XML files**, for Gradle and whatever else writes them. Only
   files newer than the run's start count, so an old result is never read
   as this one's.
4. **Anything else**: the exit code and the last lines.

An error that stops a script halfway can still exit with 0 (Godot does
this), so a `watch` line makes the run a failed one.

## Safety

- **Only approved commands run.** The setup is kept in the app's own
  settings, never read from the project: a downloaded project must not be
  able to choose what runs. The approval shows the exact program and
  arguments, and a changed command asks again. **The app asks, not the
  agent**: an agent's own request can be answered by its "Always allow" or
  its auto mode, and a changed command would slip through. A change of how
  the output is read (`results`, `watch`, `show`, `timeout`) asks nothing.
  Settings → Agents lists the approved commands, each with Remove.
- **One setup for a repository's worktrees**, kept under the main one's
  path (`Git::worktrees`). The run itself is in the agent's own folder.
- **No shell.** The program and its arguments are passed as they are, and a
  setup that names a shell with a command line (`sh -c …`) is refused.
  A name in `only` may hold letters, digits and `_ . : / * - ^ $ | [ ]`, and
  may not start with `-`.
- **The user's phone and tablet are never a test target.** Tests that need
  a device stay with the agent and its emulator.

## Taking turns

- **Whole runs go one at a time** across all tabs. A waiting one says whose
  run is ahead. Leaving two threads free for the user stays with the runners:
  two of the user's projects' do it, Gradle doesn't unless its setup says
  so (`--max-workers`).
- **Runs of named tests start at once**, since most take seconds.
- **A folder has one run at a time**, named or whole, as two tabs on it would
  share its build and its ports.
- **The other agents can see it.** `notes_read` says "idle, tests running",
  and `restart_app` doesn't restart over a run unless told to (`end_tests`),
  and says whose it is.
- **Files edited while the tests run** are named in the answer, since it may
  then be of a mix of old and new code. Only files git tracks count, as tests
  write others themselves.

## Where it is

- `src/testrun/` (Kognit's; Qt Core, with its own tests, `testrun_test`):
  `Setup` and what's wrong with one, the readers, `Run` (the build, then the
  tests, in a process group of its own, so that a stop or the time limit
  ends what the runner started too), `compare`, `merged` and `report`.
- `src/testsetups.*`: the approved commands, in
  `~/.local/share/plasmallm/test-setups.json`; and each folder's last result
  and the whole output of its last 10 runs, in `~/.cache/plasmallm/tests/`.
  A run cut short (stopped, out of time, a failed build) changes nothing of
  what was known of each test.
- `src/testqueue.*`: the turns, the commit and the changed files (by the
  files' times, so what was committed since counts too; a deleted file
  isn't seen).
- `src/agenttests.cpp`: the two tools, the app's question, the card
  (`TestsCard.qml`) and the result that comes later.
- `tests/since_test.py`: `since`, `prepare` and `folder`, in the same way.
- `tests/run_tests_test.py`: all of it in the real window, with a small
  script as the test runner.

## Building it, in slices

1. **Done.** The module (`src/testrun/`, Qt only, beside `src/blast`): the port,
   JUnit XML, running, comparing with the last run. Tests with Kognit's
   samples and one of each new format.
2. **Done.** The app's side: both tools, the approval, the wake, taking turns, what
   `notes_read` and `restart_app` say, and a card in the chat with a Stop
   button.
   The user picked the card from four pictures (2026-12-24, C of A to D):
   - **Running:** "Running the tests: 31 of 49 done, 1 failed", the time,
     Stop, and a thin bar that fills with green and red as tests end.
   - **Some failed:** "2 of 49 tests failed", the full bar (yellow for
     skipped), then the lists "Newly failing" and "Already failing last
     time", each place a link to its line, and a last line for what was
     fixed or skipped.
   - **All passed:** one line, opened by a click.
3. **"Did I break it?"** for certain, then **"does the new test fail without
   the change?"**, then **breaking the changed lines on purpose**: see the
   next section.
4. **Hints for `only`**, from the code map: "these test files may cover it".
   Never "run only these", since a wrong choice says all is well. Good for
   unit tests that name the function; useless for tests that drive the
   whole app. And `blast_radius` could end with the last run's result.
5. DroidACP shows the card (ask first; the protocol's version goes up).

## Did I break it? (slice 3)

"Newly failing" compares with the last run. This compares with a commit:
the failing tests run a second time here, then on that commit.

**The call:** `run_tests` with `since`, a git commit, as in `blast_radius`
("HEAD" for the last one). It takes the last run's failures, or the tests in
`only`. When nothing changed since that commit, it says so and names the
commit before it, as an agent often commits first and asks after.

**The answers**, one per test, in words that say only what was seen:

| Verdict | When |
|---|---|
| passes on abc1234, fails with the changes since | it failed twice here and passed there |
| failed there too | with the other message, when it failed differently |
| fails now and then | it passed the second time here; the commit isn't asked. Never counted as a pass |
| not in abc1234 | the test is newer than the commit |
| couldn't run there | the build failed, or something is missing: with the output's end |

"The changes since", not "your changes": the user or another agent may have
made them. With a runner that lists no passes, "passed" and "not there" look
the same, so the answer is a sixth one, "didn't fail at abc1234": probably
the changes, and less sure.

**The copy of the commit** is a git worktree, one per project, in
`~/.cache/plasmallm/tests/<project>/base/`. The user's own folder is never
stashed or checked out.

- It moves to the asked commit each time and keeps what git ignores
  (`build/`, `target/`), so only its first build is slow. Cargo, CMake and
  Gradle then rebuild what differs. No shared `target/`: the two folders
  would keep rebuilding each other's crates (Kognit).
- The repository's git hooks are off for it (a post-checkout hook would run).
- The app's own lists of worktrees leave it out.
- Settings shows its size next to the command; removing the command removes
  it, and so do four weeks without use.

**A fresh copy lacks what git ignores.** `cmake --build build` fails
without a configured `build/`, and Node or Python tests without their
packages. So a setup gets one more command, `prepare` (`cmake -B build`,
`npm ci`, `uv sync`), approved like the others. It runs in the copy the first
time, and again when the command changed or one of the files the setup names
for it (lockfiles, `CMakeLists.txt`).

- **Never link the main folder's `node_modules` or venv in.** An editable
  install or a workspace link leads back to the main folder, so the new code
  would be tested under the old commit's name (Kognit).
- For the same reason a command naming the project's folder by its full path
  "couldn't run there".
- Other ignored files (a `.env`, generated samples) aren't copied.

**Order:** the second run here first; then those that failed again, in the
copy. When all pass the second time, nothing old is built. The run in the copy
takes its place among the other tabs' runs like a whole run. More than 20
failures: the whole set runs instead, as it does when a runner ends at once
over a name it doesn't know (pytest, for a test newer than the commit).

- With `only`, or when no failure is known, a normal run goes first, so one
  call does it all.
- Files edited since a test was seen failing: that it passes now is told as
  that, not as "fails now and then".
- These runs don't change what is known of the tests, only the last report.

**Then, with the same copy:**

- **"Does the new test fail without the change?"**: `since` with
  `tests_from`, the test files to put on top of the old commit. A test that
  passes there too may prove nothing. It suits bug fixes: a compiled test of
  a new function "couldn't run there", and tests inside the changed file
  itself (Rust) can't be told apart.
- **Breaking the changed lines on purpose**: the only check for new code
  there. With a limit on the number and the time; "not caught" means "look
  at this".

**Who:** the verdicts, their text and the names for `only` in `src/testrun`
(Kognit); the copy, the queue, the tools, the card and Settings in the app.
The card's look is the user's pick from four pictures (2026-12-25, B of A to
D with C's headline): the answer in one sentence ("The changes since X broke 1
test"), then a row for each test with a mark for each try (here, again, on
the commit) and its verdict, what the changes broke first.

## Downsides

- Each project needs a setup once, and again when its runner changes.
- "Newly failing" compares with the last run, so it can't say which of
  several edits did it. Slice 3 narrows that down.
- The agent can edit the tests a setup runs, so approving a setup trusts
  the agent as much as approving that command in its shell does.
- Agents know `pytest` and `cargo test` from training and may keep using
  the shell. After two weeks, count both: if `run_tests` isn't chosen,
  find out why before building slice 3.
