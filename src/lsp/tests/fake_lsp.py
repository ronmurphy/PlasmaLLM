#!/usr/bin/env python3
"""A pretend language server for src/lsp's tests, in place of clangd,
rust-analyzer, qmlls or Godot. From Kognit's tools/fake-lsp.py.

It speaks the Language Server Protocol over stdin and stdout, as a real
server does. With `--port N` it plays Godot's GDScript server instead: it
listens on 127.0.0.1:N (one client at a time, staying for the next, like a
server inside an editor), prints the port it listens on (`--port 0` lets
the system pick a free one), and says which project it has open
(`gdscript_client/changeWorkspace`) before answering `initialize`. The
project is the folder it was started in, or `--project PATH`.

With `--port N`, `--listen-after MS` waits that long before it listens, as a
Godot started without its editor reads the project first. `--term-file
PATH` adds a line "term" to that file when it's asked to stop (SIGTERM),
then stops, so a test can tell a polite stop from a kill.

`--pid-file PATH` writes its process id there, so a test can check that
nothing is left running, and `--count-file PATH` adds a line to that file
each time it starts, so a test can count restarts. `--log-file PATH` adds
each method it's sent, a line each, so a test can see what it was told
even after it has gone.

How it starts and stops, like a real server at its slowest or worst:
- `--slow-init MS`: waits that long before answering `initialize`.
- `--no-init`: never answers `initialize`.
- `--refuse-init`: answers `initialize` with an error.
- `--crash-on-init`: writes "boom" to stderr and is killed by a signal on
  `initialize`.
- `--progress MS`: once `initialized`, reports work ("indexing", with a
  message and a percentage) for that long, as clangd and most servers do.
- `--status MS`: once `initialized`, says it's busy and then, after that
  long, idle (`experimental/serverStatus`), as rust-analyzer does.
- `--ignore-shutdown`: never answers `shutdown` and ignores `exit`, so only
  a kill stops it.

What it answers, about the word at the position in a document it has been
shown (one it wasn't shown is unknown to it, as to a real server), from
those documents and the project's files on disk (the shown text wins):
- definition: where `fn <word>` (or `func`, `def`, `class`, `struct`,
  `void`, `int`) is written, or nothing. With `--links`, as a list of
  LocationLinks, as clangd and rust-analyzer answer.
- references: every place the word stands alone, the last file first, so a
  test sees the client sort them.
- implementation: each type written `class X : <word>` (`public` or not),
  `class X extends <word>` or `impl <word> for X`, at X, the last file
  first. `--no-implementations` leaves implementationProvider out of the
  capabilities, as qmlls and Godot do.
- `--library PATH`: also reads the files under PATH (outside the project),
  as a real server reads the language's own library (Rust's std, the
  system's headers), and finds definitions there after the project's.
- `--slow-answers MS`: they answer after that long.
- `--content-modified`: they answer "content modified", as rust-analyzer
  does while it's still loading.

And requests only a test sends, to make it behave like a real server at its
worst:
- fake/echo: answers with the params it was sent.
- fake/env {name}: the value of that environment variable, or null.
- fake/received: the methods it has been sent so far, in order.
- fake/open: the documents open in it, with their versions, by URI.
- fake/watched: the file changes it was told of, in order.
- fake/initparams: the params `initialize` came with.
- fake/progress {ms}: reports new work for that long (a reindex).
- fake/fail {code, message}: answers with that error.
- fake/hold, then fake/release: answers release first, then hold, so
  answers come out of order.
- fake/burst {count}: that many fake/tick notifications and the answer, in
  one write.
- fake/split: the answer in pieces, with pauses between them.
- fake/ask: sends the server requests a real server sends (configuration,
  progress, registration, applyEdit, one nobody knows), and answers with
  what the client said to each, by method.
- fake/stderr {text}: writes the text to stderr.
- fake/spawn: starts `sleep 60` and answers its pid.
- fake/exit {code}: stops at once with that exit code. fake/abort: is
  killed by a signal, as a crash would be.
- fake/notjson: a message whose body isn't JSON. fake/garbage: lines with
  no header at all, as a server printing its log to stdout would.
"""

import json
import os
import pathlib
import re
import signal
import socket
import subprocess
import sys
import threading
import time
import urllib.parse

documents = {}
versions = {}
watched = []
held = []
OPTIONS = {}
received = []
init_params = {}
# Progress is reported from a thread of its own, so writes take turns.
write_lock = threading.Lock()


def read_message(incoming):
    """One message: headers, a blank line, then Content-Length bytes."""
    length = None
    while True:
        line = incoming.readline()
        if not line:
            return None
        line = line.strip()
        if not line:
            break
        name, _, value = line.decode().partition(":")
        if name.lower() == "content-length":
            length = int(value.strip())
    return json.loads(incoming.read(length))


def frame(message):
    # Not ASCII-only, so a test sees Content-Length count bytes, not
    # characters.
    body = json.dumps(message, ensure_ascii=False).encode()
    return b"Content-Length: %d\r\n\r\n" % len(body) + body


def send(outgoing, message):
    with write_lock:
        outgoing.write(frame(message))
        outgoing.flush()


def notify(outgoing, method, params):
    send(outgoing, {"jsonrpc": "2.0", "method": method, "params": params})


def later(seconds, work):
    thread = threading.Thread(target=lambda: (time.sleep(seconds), work()), daemon=True)
    thread.start()


def report_work(outgoing, token, ms):
    """Work begun now and ended after ms, with a report in between."""
    send(outgoing, {"jsonrpc": "2.0", "id": "create-" + token,
                    "method": "window/workDoneProgress/create", "params": {"token": token}})
    notify(outgoing, "$/progress", {"token": token, "value": {
        "kind": "begin", "title": "indexing", "message": "0/80", "percentage": 0}})
    notify(outgoing, "$/progress", {"token": token, "value": {
        "kind": "report", "message": "12/80", "percentage": 45}})
    later(ms / 1000, lambda: notify(outgoing, "$/progress", {"token": token, "value": {"kind": "end"}}))


def word_at(text, line, character):
    """The word at a position (columns counted in UTF-16, as the protocol
    does; ASCII here, so characters)."""
    lines = text.split("\n")
    if line >= len(lines):
        return None, 0, 0
    row = lines[line]
    start = end = min(character, len(row))
    while start > 0 and (row[start - 1].isalnum() or row[start - 1] == "_"):
        start -= 1
    while end < len(row) and (row[end].isalnum() or row[end] == "_"):
        end += 1
    return (row[start:end] or None), start, end


CODE = (".rs", ".cpp", ".h", ".hpp", ".c", ".gd", ".qml")


def read_folder(root, texts):
    """Adds the code files under `root` to `texts`, by URI."""
    for folder, subfolders, files in os.walk(root):
        subfolders[:] = sorted(d for d in subfolders if not d.startswith("."))
        for name in sorted(files):
            if name.endswith(CODE):
                path = os.path.join(folder, name)
                with open(path, encoding="utf-8", errors="replace") as f:
                    texts[pathlib.Path(path).as_uri()] = f.read()


def project_texts():
    """The project's files by URI, from the disk, then the shown ones, then
    the library's (--library)."""
    texts = {}
    root = urllib.parse.unquote(urllib.parse.urlparse(init_params.get("rootUri", "")).path)
    if root:
        read_folder(root, texts)
    texts.update(documents)
    if "--library" in OPTIONS:
        library = {}
        read_folder(OPTIONS["--library"], library)
        for uri, text in library.items():
            texts.setdefault(uri, text)
    return texts


def asked_word(params):
    uri = params["textDocument"]["uri"]
    if uri not in documents:
        return None
    pos = params["position"]
    word, _, _ = word_at(documents[uri], pos["line"], pos["character"])
    return word


def place(uri, number, start, end):
    if "--links" in OPTIONS:
        span = {"start": {"line": number, "character": start}, "end": {"line": number, "character": end}}
        return {"targetUri": uri, "targetRange": span, "targetSelectionRange": span}
    return {"uri": uri, "range": {"start": {"line": number, "character": start},
                                  "end": {"line": number, "character": end}}}


def definition(params):
    word = asked_word(params)
    if not word:
        return None
    for uri, text in project_texts().items():
        for number, row in enumerate(text.split("\n")):
            found = re.search(r"\b(?:fn|func|def|class|struct|void|int)\s+(%s)\b" % re.escape(word), row)
            if found:
                answer = place(uri, number, found.start(1), found.end(1))
                return [answer] if "--links" in OPTIONS else answer
    return None


def references(params):
    word = asked_word(params)
    if not word:
        return None
    found = []
    for uri, text in sorted(project_texts().items(), reverse=True):
        for number, row in enumerate(text.split("\n")):
            for match in re.finditer(r"(?<!\w)%s(?!\w)" % re.escape(word), row):
                found.append({"uri": uri, "range": {"start": {"line": number, "character": match.start()},
                                                    "end": {"line": number, "character": match.end()}}})
    return found


def implementation(params):
    word = asked_word(params)
    if not word:
        return None
    found = []
    pattern = (r"\b(?:class|struct)\s+(\w+)\s*:\s*(?:(?:public|protected|private)\s+)?%s\b"
               r"|\bclass\s+(\w+)\s+extends\s+%s\b|\bimpl\s+%s\s+for\s+(\w+)") % ((re.escape(word),) * 3)
    for uri, text in sorted(project_texts().items(), reverse=True):
        for number, row in enumerate(text.split("\n")):
            for match in re.finditer(pattern, row):
                group = next(g for g in (1, 2, 3) if match.group(g))
                found.append(place(uri, number, match.start(group), match.end(group)))
    return found


# What fake/ask sends, as a real server would, with string and number ids.
ASKED = [
    ("a1", "workspace/configuration",
     {"items": [{"section": "rust-analyzer"}, {"section": "nobody"}, {}]}),
    (2, "workspace/workspaceFolders", None),
    ("a3", "window/workDoneProgress/create", {"token": "indexing"}),
    ("a4", "client/registerCapability", {"registrations": []}),
    ("a5", "workspace/applyEdit", {"edit": {}}),
    ("a6", "workspace/inlayHint/refresh", None),
    ("a7", "window/showDocument", {"uri": "file:///x"}),
    ("a8", "nobody/knows", {}),
]


def ask(incoming, outgoing):
    by_id = {}
    for ident, method, params in ASKED:
        message = {"jsonrpc": "2.0", "id": ident, "method": method}
        if params is not None:
            message["params"] = params
        send(outgoing, message)
        by_id[json.dumps(ident)] = method
    answers = {}
    while len(answers) < len(ASKED):
        message = read_message(incoming)
        if message is None:
            return answers
        key = json.dumps(message.get("id"))
        if key in by_id and "method" not in message:
            answer = dict(message)
            answer.pop("jsonrpc", None)
            answer.pop("id", None)
            answers[by_id[key]] = answer
    return answers


def serve(incoming, outgoing, project=None):
    """Answer one client until it goes. `project`: say it, as Godot does."""
    while True:
        message = read_message(incoming)
        if message is None:
            return
        method = message.get("method")
        params = message.get("params", {})
        ident = message.get("id")
        if method is None:
            continue  # the client's answer to one of our requests
        received.append(method)
        if "--log-file" in OPTIONS:
            with open(OPTIONS["--log-file"], "a") as f:
                f.write(method + "\n")

        def reply(result):
            send(outgoing, {"jsonrpc": "2.0", "id": ident, "result": result})

        if method == "initialize":
            init_params.clear()
            init_params.update(params)
            if "--crash-on-init" in OPTIONS:
                sys.stderr.write("boom: crashed on initialize\n")
                sys.stderr.flush()
                os.kill(os.getpid(), signal.SIGKILL)
            if "--no-init" in OPTIONS:
                continue
            if "--refuse-init" in OPTIONS:
                send(outgoing, {"jsonrpc": "2.0", "id": ident,
                                "error": {"code": -32603, "message": "no compile_commands.json"}})
                continue
            if "--slow-init" in OPTIONS:
                time.sleep(int(OPTIONS["--slow-init"]) / 1000)
            if project:
                send(outgoing, {"jsonrpc": "2.0", "method": "gdscript_client/changeWorkspace",
                                "params": {"path": project}})
            capabilities = {"definitionProvider": True, "referencesProvider": True,
                            "textDocumentSync": 1}
            if "--no-implementations" not in OPTIONS:
                capabilities["implementationProvider"] = True
            reply({"capabilities": capabilities})
        elif method == "initialized":
            if "--progress" in OPTIONS:
                report_work(outgoing, "index", int(OPTIONS["--progress"]))
            if "--status" in OPTIONS:
                notify(outgoing, "experimental/serverStatus",
                       {"health": "ok", "quiescent": False, "message": "loading the workspace"})
                later(int(OPTIONS["--status"]) / 1000, lambda: notify(
                    outgoing, "experimental/serverStatus", {"health": "ok", "quiescent": True}))
        elif method == "shutdown":
            if "--ignore-shutdown" not in OPTIONS:
                reply(None)
        elif method == "textDocument/didOpen":
            documents[params["textDocument"]["uri"]] = params["textDocument"]["text"]
            versions[params["textDocument"]["uri"]] = params["textDocument"]["version"]
        elif method == "textDocument/didChange":
            documents[params["textDocument"]["uri"]] = params["contentChanges"][-1]["text"]
            versions[params["textDocument"]["uri"]] = params["textDocument"]["version"]
        elif method == "textDocument/didClose":
            documents.pop(params["textDocument"]["uri"], None)
            versions.pop(params["textDocument"]["uri"], None)
        elif method == "workspace/didChangeWatchedFiles":
            watched.extend(params["changes"])
        elif method in ("textDocument/definition", "textDocument/references", "textDocument/implementation"):
            if "--content-modified" in OPTIONS:
                send(outgoing, {"jsonrpc": "2.0", "id": ident,
                                "error": {"code": -32801, "message": "content modified"}})
                continue
            answer = (definition(params) if method.endswith("definition")
                      else references(params) if method.endswith("references") else implementation(params))
            if "--slow-answers" in OPTIONS:
                later(int(OPTIONS["--slow-answers"]) / 1000,
                      lambda ident=ident, answer=answer: send(
                          outgoing, {"jsonrpc": "2.0", "id": ident, "result": answer}))
            else:
                reply(answer)
        elif method == "fake/open":
            reply(versions)
        elif method == "fake/watched":
            reply(watched)
        elif method == "exit":
            if "--ignore-shutdown" not in OPTIONS:
                return
        elif method == "fake/echo":
            reply(params)
        elif method == "fake/env":
            reply(os.environ.get(params.get("name", "")))
        elif method == "fake/received":
            reply(received)
        elif method == "fake/initparams":
            reply(init_params)
        elif method == "fake/progress":
            report_work(outgoing, "again", params.get("ms", 300))
            reply(None)
        elif method == "fake/fail":
            send(outgoing, {"jsonrpc": "2.0", "id": ident,
                            "error": {"code": params.get("code", -32603),
                                      "message": params.get("message", "it failed")}})
        elif method == "fake/hold":
            held.append(ident)
        elif method == "fake/release":
            reply("released")
            while held:
                send(outgoing, {"jsonrpc": "2.0", "id": held.pop(0), "result": "held"})
        elif method == "fake/burst":
            count = params.get("count", 10)
            data = b"".join(frame({"jsonrpc": "2.0", "method": "fake/tick", "params": {"n": n}})
                            for n in range(count))
            outgoing.write(data + frame({"jsonrpc": "2.0", "id": ident, "result": count}))
            outgoing.flush()
        elif method == "fake/split":
            data = frame({"jsonrpc": "2.0", "id": ident, "result": "whole – in pieces"})
            # Mid-header, mid-blank-line and mid-body.
            for piece in (data[:7], data[7:19], data[19:-5], data[-5:]):
                outgoing.write(piece)
                outgoing.flush()
                time.sleep(0.05)
        elif method == "fake/ask":
            reply(ask(incoming, outgoing))
        elif method == "fake/stderr":
            sys.stderr.write(params.get("text", ""))
            sys.stderr.flush()
            reply(None)
        elif method == "fake/spawn":
            # Not holding our pipes, so only a signal can end it early.
            child = subprocess.Popen(["sleep", "60"], stdin=subprocess.DEVNULL,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            reply({"pid": child.pid})
        elif method == "fake/exit":
            outgoing.flush()
            os._exit(params.get("code", 0))
        elif method == "fake/abort":
            os.kill(os.getpid(), signal.SIGKILL)
        elif method == "fake/notjson":
            outgoing.write(b"Content-Length: 9\r\n\r\nnot json!")
            outgoing.flush()
        elif method == "fake/garbage":
            outgoing.write(b"a log line, not a message\n" * 1000)
            outgoing.flush()
        elif ident is not None:
            # shutdown, and anything else asked: nothing to say.
            reply(None)


def main():
    args = sys.argv[1:]
    for n, arg in enumerate(args):
        if arg.startswith("--"):
            has_value = n + 1 < len(args) and not args[n + 1].startswith("--")
            OPTIONS[arg] = args[n + 1] if has_value else True
    if "--pid-file" in args:
        with open(args[args.index("--pid-file") + 1], "w") as f:
            f.write(str(os.getpid()))
    if "--count-file" in OPTIONS:
        with open(OPTIONS["--count-file"], "a") as f:
            f.write("start\n")
    if "--term-file" in OPTIONS:
        def asked_to_stop(signum, frame):
            with open(OPTIONS["--term-file"], "a") as f:
                f.write("term\n")
            os._exit(0)
        signal.signal(signal.SIGTERM, asked_to_stop)
    if "--port" not in args:
        serve(sys.stdin.buffer, sys.stdout.buffer)
        return
    port = int(args[args.index("--port") + 1])
    project = os.getcwd()
    if "--project" in args:
        project = args[args.index("--project") + 1]
    if "--listen-after" in OPTIONS:
        time.sleep(int(OPTIONS["--listen-after"]) / 1000)
    listener = socket.socket()
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", port))
    listener.listen()
    print(listener.getsockname()[1], flush=True)
    while True:
        client, _ = listener.accept()
        with client:
            try:
                serve(client.makefile("rb"), client.makefile("wb"), project)
            except (OSError, ValueError):
                pass


if __name__ == "__main__":
    main()
