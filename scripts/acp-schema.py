#!/usr/bin/env python3
"""Shows ACP types from the protocol's JSON schema, compactly (descriptions
left out), for checking what a message may carry.

    scripts/acp-schema.py                       list the type names
    scripts/acp-schema.py SessionUpdate Plan    those types
    scripts/acp-schema.py --v2 ...              the experimental v2 schema
    scripts/acp-schema.py --schema FILE ...     another schema file

By default it reads the schema that ships with the installed Claude adapter
(@agentclientprotocol/claude-agent-acp, in npm's global folder).
"""

import glob
import json
import os
import sys

args = sys.argv[1:]
version = "v1"
schema_path = None
if args[:1] == ["--v2"]:
    version, args = "v2", args[1:]
if args[:1] == ["--schema"] and len(args) > 1:
    schema_path, args = args[1], args[2:]
if schema_path is None:
    roots = [os.path.expanduser("~/.local/lib/node_modules"), "/usr/lib/node_modules", "/usr/local/lib/node_modules"]
    found = [p for root in roots for p in glob.glob(
        f"{root}/@agentclientprotocol/claude-agent-acp/node_modules/@agentclientprotocol/sdk/schema/{version}/schema.json")]
    if not found:
        sys.exit("No ACP schema found; install claude-agent-acp, or pass --schema FILE")
    schema_path = found[0]

schema = json.load(open(schema_path))
defs = schema.get("$defs") or schema.get("definitions") or {}


def short(node):
    if isinstance(node, dict):
        return {k: short(v) for k, v in node.items()
                if not (k in ("description", "title", "examples") and not isinstance(v, dict))
                and k != "x-deserialize-default-on-error"}
    if isinstance(node, list):
        return [short(x) for x in node]
    return node


if not args:
    print(f"{schema_path}\n")
    print("\n".join(sorted(defs)))
    sys.exit()
for name in args:
    if name not in defs:
        print(f"### {name}: not in the schema")
        continue
    print("###", name)
    print(json.dumps(short(defs[name]), separators=(",", ":")))
