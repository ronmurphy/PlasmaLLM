#!/usr/bin/env python3
"""Headless test of blast_radius's card on devices (companion protocol 24,
designed with DroidACP): the card goes to a device that knows 24 as
`_plasmallm/blast` after the turn ends and before the message to the agent,
with the lines around each finding (`code`) and no computer paths; a device
on 23 gets none of it. A device's `_plasmallm/blast_not_a_problem` does what
the window's button does, and `_plasmallm/blast_marked` reaches every device
on the chat, the sender first. A device that joins later finds the card at
its place in the history, as marked now. Undo, and nothing is kept.

    python3 tests/blast_phone_test.py            (after building)

The window runs offscreen with the mock agent in a small Python project;
phones as in phone_test.py. BLAST_PHONE_TEST_PORT picks the port (default
18779).
"""

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import OWN_PHONE, OWN_TABLET, Phone, RpcError, check, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("BLAST_PHONE_TEST_PORT", "18779"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"
FILES = {
    "lib.py": "def load(path):\n    return path\n",
    "main.py": "from lib import load\n\nprint(load('x'))\n",
}
# The pause lets the app read the map the turn starts with; then lib.py's
# function is renamed, as a command would, and main.py still calls it.
RENAME = "wait 0.3\ntouch lib.py def reload(path):\\n    return path"


def init_params(protocol):
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "blast-phone-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": protocol}}}


def start_app(stage, cwd):
    config = os.path.join(stage, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=false\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents=false\n")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"), TMPDIR=stage,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")
    log = os.path.join(stage, "window.log")
    app = subprocess.Popen([pt.PREVIEW, "--config", config, "--verbose", "--command", MOCK, "--cwd", cwd],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    return app, log


def read_more(phone, seconds):
    try:
        phone.wait(lambda m: False, seconds)
    except TimeoutError:
        pass


def until(phone, condition, what, timeout=20):
    """Reads into the phone's inbox, keeping everything in order, until `condition()`."""
    end = time.time() + timeout
    while not condition():
        if time.time() > end:
            raise TimeoutError(f"{phone.name}: no {what} within {timeout} s")
        read_more(phone, 0.2)


def methods(phone):
    return [m.get("method") for m in phone.inbox]


def of(phone, method):
    return [m["params"] for m in phone.inbox if m.get("method") == method]


def app_turn_index(phone):
    """Where the turn of the app's message to the agent starts."""
    for i, m in enumerate(phone.inbox):
        if m.get("method") == "_plasmallm/turn" and m["params"].get("state") == "started" and m["params"].get("by") == "app":
            return i
    return -1


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-blast-phone-")
    alpha = os.path.join(stage, "alpha")
    os.makedirs(os.path.join(stage, "claude", "sessions"))
    os.makedirs(alpha)
    hour_ago = time.time() - 3600
    for name, text in FILES.items():
        path = os.path.join(alpha, name)
        with open(path, "w") as f:
            f.write(text)
        os.utime(path, (hour_ago, hour_ago))
    with open(os.path.join(stage, "store.json"), "w") as f:
        json.dump({"sessions": {}}, f)
    print(f"Working in {stage}")
    app, log = start_app(stage, alpha)
    ok = False
    try:
        wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
        phone = Phone(OWN_PHONE, "phone (24)")
        sid = phone.request("initialize", init_params(24))["_meta"]["plasmallm"]["sessionId"]
        old = Phone(OWN_TABLET, "tablet (23)")
        old.request("initialize", init_params(23))
        old.request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})

        print("A turn that breaks something")
        phone.inbox.clear()
        old.inbox.clear()
        phone.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": RENAME}]})
        until(phone, lambda: of(phone, "_plasmallm/blast"), "the card")
        card = of(phone, "_plasmallm/blast")[0]
        found = card.get("findings") or []
        check(card.get("sessionId") == sid and card.get("id", "").startswith("plasmallm-blast-") and card.get("told") == "told",
              "the card comes to the device on 24, for its chat, saying the agent was told", {k: card.get(k) for k in ("sessionId", "id", "told")})
        check(card.get("text", "").startswith("blast radius has found:\nmain.py > load > 3 - ")
              and card["text"].splitlines()[-1].startswith("Changed: 1 file."), "with the report's text", card.get("text"))
        first = found[0] if found else {}
        check(len(found) == 1 and first.get("rel") == "main.py" and first.get("line") == 3 and first.get("name") == "load"
              and first.get("how") == "by name" and first.get("notAProblem") is False
              and first.get("reason", "").startswith("load() was renamed to reload in lib.py"),
              "one finding: its place, name, reason and how", found)
        check(first.get("key") == "main.py\nload\n" + first.get("reason", ""), "its key: the file, the name and the reason", first.get("key"))
        check("path" not in first, "no computer paths", sorted(first))
        check(first.get("code") == {"first": 1, "lines": ["from lib import load", "", "print(load('x'))"]},
              "and the lines around it (the file has none after it)", first.get("code"))
        # The agent's turn for the message comes after the card.
        until(phone, lambda: app_turn_index(phone) >= 0 and any(
            m.get("method") == "_plasmallm/turn" and m["params"].get("state") == "ended" for m in phone.inbox[app_turn_index(phone):]),
            "the app's turn and its end")
        order = methods(phone)
        check(order.index("_plasmallm/blast") < app_turn_index(phone),
              "before the turn of the app's message to the agent", [m for m in order if m != "session/update"])
        read_more(old, 1.0)
        told = "".join(u["update"]["content"].get("text", "") for u in old.updates("user_message_chunk"))
        check("_plasmallm/blast" not in methods(old) and "Plasma LLM checks what each of your turns changed (blast_radius)" in told,
              "the device on 23 gets no card, only the message to the agent, as before", [m for m in methods(old) if m != "session/update"])

        print("Not a problem, from the device")
        phone.inbox.clear()
        later = Phone(OWN_TABLET, "tablet (24), later")
        later.request("initialize", init_params(24))
        later.request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})
        later.inbox.clear()
        rid = phone.send_request("_plasmallm/blast_not_a_problem", {"sessionId": sid, "key": first["key"], "notAProblem": True})
        answer = phone.wait(lambda m: m.get("id") == rid and "method" not in m, 10, "the answer")
        marked = of(phone, "_plasmallm/blast_marked")
        check(answer.get("result") == {} and marked == [{"sessionId": sid, "cwd": alpha, "key": first["key"], "notAProblem": True}],
              "answered, after its own blast_marked", (answer, marked))
        read_more(later, 0.5)
        check(of(later, "_plasmallm/blast_marked") == marked, "another device on the chat is told too", of(later, "_plasmallm/blast_marked"))
        with open(os.path.join(stage, "data", "plasmallm", "blast-not-a-problem.json")) as f:
            kept = json.load(f)
        check(kept == {alpha: [first["key"]]}, "kept for the project, as the window's button keeps it", kept)
        for bad, reason in (({"sessionId": sid}, "invalid_params"), ({"sessionId": sid, "key": first["key"], "notAProblem": "yes"}, "invalid_params"),
                            ({"sessionId": "another-chat", "key": first["key"]}, "not_open_chat")):
            try:
                phone.request("_plasmallm/blast_not_a_problem", bad)
                check(False, f"refused: {bad}")
            except RpcError as e:
                check(e.plasma.get("reason") == reason, f"{reason} for {sorted(bad)}", e.plasma)

        print("A device that joins later")
        later.inbox.clear()
        rid = later.send_request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})
        later.wait(lambda m: m.get("id") == rid and "method" not in m, 30, "the history")
        history = [m for m in later.inbox if m.get("method") in ("session/update", "_plasmallm/blast")]
        at = next((i for i, m in enumerate(history) if m.get("method") == "_plasmallm/blast"), -1)
        kept_card = history[at]["params"] if at >= 0 else {}
        check(at >= 0 and kept_card.get("id") == card["id"] and kept_card["findings"][0]["notAProblem"] is True,
              "the card is in its history, as marked now", kept_card.get("findings"))
        before = [m["params"]["update"] for m in history[:at]]
        after = [m["params"]["update"] for m in history[at + 1:]]
        check(any(u.get("sessionUpdate") == "agent_message_chunk" and "Done." in u["content"].get("text", "") for u in before)
              and any(u.get("sessionUpdate") == "user_message_chunk" and "(blast_radius)" in u["content"].get("text", "") for u in after),
              "at its place: after the turn, before the message to the agent",
              ([u.get("sessionUpdate") for u in before[-3:]], [u.get("sessionUpdate") for u in after[:2]]))
        # With only the last messages: the card is in the turn before them,
        # so it comes with the earlier page, marked so.
        later.inbox.clear()
        rid = later.send_request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": [], "_meta": {"plasmallm": {"history": 2}}})
        answer = later.wait(lambda m: m.get("id") == rid and "method" not in m, 30, "the last messages")
        cursor = answer["result"]["_meta"]["plasmallm"]["history"].get("before")
        check("_plasmallm/blast" not in methods(later) and cursor, "the last two messages: the card isn't among them", methods(later))
        later.inbox.clear()
        rid = later.send_request("_plasmallm/history", {"sessionId": sid, "before": cursor})
        later.wait(lambda m: m.get("id") == rid and "method" not in m, 30, "the earlier page")
        earlier = of(later, "_plasmallm/blast")
        check(len(earlier) == 1 and earlier[0]["_meta"]["plasmallm"].get("earlier") is True and earlier[0]["id"] == card["id"],
              "it comes with the page before, marked earlier", earlier)
        old.inbox.clear()
        rid = old.send_request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})
        old.wait(lambda m: m.get("id") == rid and "method" not in m, 30, "the history")
        check("_plasmallm/blast" not in methods(old), "the device on 23 doesn't get it in the history either")

        print("Undo")
        phone.inbox.clear()
        later.inbox.clear()
        phone.request("_plasmallm/blast_not_a_problem", {"sessionId": sid, "key": first["key"], "notAProblem": False})
        read_more(later, 0.5)
        check(of(phone, "_plasmallm/blast_marked")[-1:] == [{"sessionId": sid, "cwd": alpha, "key": first["key"], "notAProblem": False}]
              and of(later, "_plasmallm/blast_marked")[-1:] == of(phone, "_plasmallm/blast_marked")[-1:],
              "both devices are told it's taken back", (of(phone, "_plasmallm/blast_marked"), of(later, "_plasmallm/blast_marked")))
        with open(os.path.join(stage, "data", "plasmallm", "blast-not-a-problem.json")) as f:
            kept = json.load(f)
        check(kept == {}, "and nothing is kept", kept)
        for device in (phone, old, later):
            device.close()
        ok = True
    finally:
        app.terminate()
        try:
            app.wait(15)
        except subprocess.TimeoutExpired:
            app.kill()
        if ok:
            shutil.rmtree(stage, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    try:
        main()
    except (AssertionError, TimeoutError, ConnectionError, RpcError, socket.timeout) as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        sys.exit(1)
