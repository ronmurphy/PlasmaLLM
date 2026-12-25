#!/usr/bin/env python3
"""Runs the test suites side by side, like a parallel build.

    python3 tests/run_all.py              # every suite
    python3 tests/run_all.py notes tabs   # only these (names without _test.py;
                                          # also markdown, codemap and lsp: build first)
    python3 tests/run_all.py -j 4         # at most 4 at a time

By default it runs as many at once as the computer has threads, less two,
so the computer stays usable meanwhile; and it runs them at a lower
priority (nice). Each suite's output goes to a file in a folder of its own
(printed at the start), and the suites' own folders go in it too (TMPDIR).
A suite that fails has its last lines printed, and the folder is kept; when
all pass, it's removed, as /tmp is often kept in memory and fills up. The
suites never share a port, a home or a folder, which is what lets them run
together.
"""

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The slowest first, so the last to start aren't the ones still running at
# the end (rough times, seconds, alone on the computer).
SLOW_FIRST = ["people", "journal", "wake", "compact", "prompt_cache", "lsp_tools", "tablet", "tabs", "remote", "ui", "restart", "phone",
              "notes", "chat_layout", "chat_motion", "elsewhere", "todo", "terminal", "show"]
MARKDOWN = "markdown"  # tests/markdown_test.qml, run by Qt's qml tool
CODEMAP = "codemap"  # src/codemap/tests, a program the build makes
LSP = "lsp"  # src/lsp/tests, likewise
# src/blast/tests: the check itself, and a language server's word on it
# (tests/blast_test.py is the app's side, "blast").
BLAST_CHECK = "blast_check"
BLAST_LSP = "blast_lsp"
GIT = "git"  # src/git/tests: worktrees, and the folder the code tools read; needs git
TESTRUN = "testrun"  # src/testrun/tests: running tests and reading their results ("run_tests" is the app's side)
COMMANDSTART = "commandstart"  # src/tests: "Always allow" by how a command starts
PROGRAMS = {CODEMAP: "codemap_test", LSP: "lsp_test", BLAST_CHECK: "blast_test", BLAST_LSP: "blast_lsp_test", GIT: "git_test", COMMANDSTART: "commandstart_test",
            TESTRUN: "testrun_test"}


def suites():
    names = sorted(os.path.basename(path)[:-len("_test.py")] for path in glob.glob(os.path.join(ROOT, "tests", "*_test.py")))
    names.sort(key=lambda name: SLOW_FIRST.index(name) if name in SLOW_FIRST else len(SLOW_FIRST))
    return names + [MARKDOWN] + list(PROGRAMS)


def command(name):
    if name == MARKDOWN:
        return ["/usr/lib/qt6/bin/qml", os.path.join(ROOT, "tests", "markdown_test.qml")]
    if name in PROGRAMS:
        return [os.path.join(ROOT, "build", "bin", PROGRAMS[name])]
    return [sys.executable, os.path.join(ROOT, "tests", f"{name}_test.py")]


def run(name, folder):
    env = dict(os.environ, TMPDIR=folder)  # removed with the folder when all pass
    if name == MARKDOWN:
        env.update(QT_FORCE_STDERR_LOGGING="1", QT_QPA_PLATFORM="offscreen")
    log = os.path.join(folder, f"{name}.log")
    started = time.monotonic()
    with open(log, "w") as out:
        code = subprocess.run(command(name), cwd=ROOT, env=env, stdout=out, stderr=subprocess.STDOUT,
                              preexec_fn=lambda: os.nice(10)).returncode
    text = open(log, errors="replace").read()
    checks = re.findall(r"All (\d+) (?:checks |tests )?passed", text)
    return name, code, time.monotonic() - started, int(checks[-1]) if checks else None, text


def main():
    parser = argparse.ArgumentParser(description="Run the test suites side by side.")
    parser.add_argument("names", nargs="*", help="suites to run (default: all), e.g. notes tabs markdown")
    parser.add_argument("-j", "--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2),
                        help="suites at once (default: the threads less two)")
    args = parser.parse_args()
    known = suites()
    names = args.names or known
    unknown = [name for name in names if name not in known]
    if unknown:
        parser.error(f"no suite {', '.join(unknown)}; there are: {', '.join(known)}")

    folder = tempfile.mkdtemp(prefix="plasmallm-tests-")
    print(f"{len(names)} suites, {min(args.jobs, len(names))} at a time; their output in {folder}", flush=True)
    started = time.monotonic()
    failed = []
    total = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(run, name, folder) for name in names]
        for future in as_completed(futures):
            name, code, seconds, checks, text = future.result()
            if code == 0:
                total += checks or 0
                print(f"  ok      {name:<12} {f'{checks} checks' if checks else '':<11} {seconds:5.0f} s", flush=True)
            else:
                failed.append(name)
                tail = "\n".join("          " + line for line in text.rstrip().splitlines()[-15:])
                print(f"  FAILED  {name:<12} (exit {code})   {seconds:5.0f} s\n{tail}", flush=True)
    minutes = (time.monotonic() - started) / 60
    if failed:
        print(f"{len(failed)} of {len(names)} failed ({', '.join(failed)}) in {minutes:.1f} min; the output is in {folder}")
        sys.exit(1)
    print(f"All {len(names)} suites passed ({total} checks) in {minutes:.1f} min.")
    shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    main()
