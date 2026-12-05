#!/usr/bin/env python3
"""Tests the build number (TASKLIST item 54, cmake/BuildNumber.cmake): run
on throwaway git repositories, and in the window's --version.

    python3 tests/build_number_test.py

- No git repository, or one with no commit yet: "dev".
- Two commits: "b2 <short hash>"; an uncommitted change, or an untracked
  file, adds "+": "b2+ <hash>".
- Run again with nothing changed, the header isn't written (so nothing is
  rebuilt); with a change, it is.
- The version is VERSION_BASE and the commit count ("0.2.2"), and
  VERSION_FALLBACK without git.
- plasmallm-preview --version gives "<project()'s major.minor>.<commits>, build
  <the header's number>", whose hash is a commit of this repository.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
SCRIPT = os.path.join(ROOT, "cmake", "BuildNumber.cmake")
check = pt.check


def git(folder, *args):
    return subprocess.run(["git", "-C", folder, "-c", "user.name=Test", "-c", "user.email=test@example.invalid", *args],
                          check=True, capture_output=True, text=True).stdout.strip()


def number(folder, header, name="PLASMALLM_BUILD"):
    subprocess.run(["cmake", f"-DSOURCE_DIR={folder}", f"-DOUTPUT={header}", "-DVERSION_BASE=0.2", "-DVERSION_FALLBACK=0.2.0",
                    "-P", SCRIPT], check=True, capture_output=True)
    text = open(header).read()
    found = re.search(r'#define ' + name + r' "([^"]*)"', text)
    return found.group(1) if found else text


def version(folder, header):
    return number(folder, header, "PLASMALLM_VERSION")


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-buildnumber-")
    header = os.path.join(work, "generated", "plasmallm-build.h")
    try:
        plain = os.path.join(work, "plain")
        os.makedirs(plain)
        check(number(plain, header) == "dev", "a folder without git: dev", number(plain, header))
        check(version(plain, header) == "0.2.0", "and the version is project()'s own", version(plain, header))

        repo = os.path.join(work, "repo")
        os.makedirs(repo)
        git(repo, "init", "-q")
        check(number(repo, header) == "dev", "a repository with no commit yet: dev", number(repo, header))
        with open(os.path.join(repo, "a.txt"), "w") as f:
            f.write("one\n")
        git(repo, "add", "a.txt")
        git(repo, "commit", "-q", "-m", "one")
        with open(os.path.join(repo, "a.txt"), "w") as f:
            f.write("two\n")
        git(repo, "commit", "-q", "-am", "two")
        short = git(repo, "rev-parse", "--short", "HEAD")
        check(number(repo, header) == f"b2 {short}", "two commits: the count and the short hash", (number(repo, header), short))
        check(version(repo, header) == "0.2.2", "and the version ends in the count", version(repo, header))

        # Unchanged: not written again (an old time stays old).
        os.utime(header, (1_000_000_000, 1_000_000_000))
        number(repo, header)
        check(os.stat(header).st_mtime == 1_000_000_000, "run again with nothing changed, the header isn't rewritten")

        with open(os.path.join(repo, "a.txt"), "w") as f:
            f.write("three\n")
        check(number(repo, header) == f"b2+ {short}", "an uncommitted change adds +", number(repo, header))
        check(os.stat(header).st_mtime != 1_000_000_000, "and the header is rewritten")
        git(repo, "checkout", "-q", "a.txt")
        with open(os.path.join(repo, "new.txt"), "w") as f:
            f.write("untracked\n")
        check(number(repo, header) == f"b2+ {short}", "so does an untracked file", number(repo, header))
        os.remove(os.path.join(repo, "new.txt"))
        check(number(repo, header) == f"b2 {short}", "and without them, no +", number(repo, header))

        # This repository's build.
        text = open(os.path.join(ROOT, "build", "generated", "plasmallm-build.h")).read()
        built = re.search(r'#define PLASMALLM_BUILD "([^"]*)"', text).group(1)
        ours = re.search(r'#define PLASMALLM_VERSION "([^"]*)"', text).group(1)
        base = re.search(r"project\(plasmallm VERSION (\d+)\.(\d+)\.", open(os.path.join(ROOT, "CMakeLists.txt")).read())
        out = subprocess.run([pt.PREVIEW, "--version"], capture_output=True, text=True, timeout=30,
                             env=dict(os.environ, QT_QPA_PLATFORM="offscreen")).stdout.strip()
        check(out == f"plasmallm-preview {ours}, build {built}", "--version gives the version and the build number", (out, built))
        found = re.fullmatch(r"b(\d+)\+? ([0-9a-f]{7,})", built)
        check(found and ours == f"{base.group(1)}.{base.group(2)}.{found.group(1)}", "the version is project()'s major.minor and the count",
              (ours, built))
        check(found and subprocess.run(["git", "-C", ROOT, "cat-file", "-e", found.group(2) + "^{commit}"]).returncode == 0
              and int(git(ROOT, "rev-list", "--count", found.group(2))) == int(found.group(1)),
              "whose hash is a commit here, with that many commits up to it", built)
    except (AssertionError, subprocess.CalledProcessError, OSError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {work})")
        sys.exit(1)
    shutil.rmtree(work, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
