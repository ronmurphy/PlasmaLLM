#!/usr/bin/env python3
"""A stand-in for RTK's `rtk gain -p --daily --format json`, for the tests
(PLASMALLM_RTK_COMMAND): yesterday's and today's savings in a project. With
FAKE_RTK_LOG set, it adds its arguments and folder there, one JSON line a call."""

import datetime
import json
import os
import sys

if os.environ.get("FAKE_RTK_LOG"):
    with open(os.environ["FAKE_RTK_LOG"], "a") as f:
        f.write(json.dumps({"args": sys.argv[1:], "cwd": os.getcwd()}) + "\n")
today = datetime.date.today()
print(json.dumps({
    "summary": {"total_commands": 90, "total_input": 158000, "total_output": 110000, "total_saved": 48000},
    "daily": [
        {"date": (today - datetime.timedelta(days=1)).isoformat(), "commands": 50, "input_tokens": 100000,
         "output_tokens": 70000, "saved_tokens": 30000, "savings_pct": 30.0},
        {"date": today.isoformat(), "commands": 40, "input_tokens": 58000, "output_tokens": 40000,
         "saved_tokens": 18000, "savings_pct": 31.03},
    ],
}, indent=2))
