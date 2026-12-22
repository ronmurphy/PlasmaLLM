#!/usr/bin/env python3
"""A stand-in for the `tailscale` command, for testing phone access
(PLASMALLM_TAILSCALE_COMMAND="python3 tests/fake_tailscale.py").

This computer is 127.0.0.1. Other loopback addresses are other devices, so a
test picks who it is by the source address it connects from:
  127.0.0.2  a phone of the same account
  127.0.0.5  a tablet of the same account
  127.0.0.3  a phone of another account
  127.0.0.4  a tagged device (owned by the tailnet, not a person)
  127.0.0.7  a device Tailscale can't answer for: whois dies (as when it's
             killed for taking too long)
Anything else is unknown to Tailscale.
"""

import json
import os
import signal
import sys

OWNER = "owner@example.test"
DEVICES = {
    "127.0.0.1": (OWNER, "laptop", []),
    "127.0.0.2": (OWNER, "pixel", []),
    "127.0.0.5": (OWNER, "tablet", []),
    "127.0.0.3": ("someone-else@example.test", "strangers-phone", []),
    "127.0.0.4": ("tagged-devices", "build-server", ["tag:server"]),
}

args = sys.argv[1:]
if args[:2] == ["ip", "-4"]:
    print("127.0.0.1")
elif args[:2] == ["whois", "--json"] and len(args) == 3:
    if args[2] == "127.0.0.7":
        os.kill(os.getpid(), signal.SIGKILL)
    if args[2] not in DEVICES:
        sys.stderr.write(f"no match for IP:port {args[2]}\n")
        sys.exit(1)
    login, name, tags = DEVICES[args[2]]
    node = {"Name": f"{name}.example.ts.net.", "ComputedName": name, "Hostinfo": {"Hostname": name}}
    if tags:
        node["Tags"] = tags
    print(json.dumps({"Node": node, "UserProfile": {"LoginName": login, "DisplayName": name}}))
else:
    sys.stderr.write(f"fake tailscale: unsupported {args}\n")
    sys.exit(2)
