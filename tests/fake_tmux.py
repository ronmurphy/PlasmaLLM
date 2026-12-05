#!/usr/bin/env python3
"""A stand-in for `tmux list-panes -a -F '#{pane_id} #{window_index}'`, for
the tests of chats open in another Claude (PLASMALLM_TMUX_COMMAND="python3
tests/fake_tmux.py"). Pane %6 is in the window numbered 3, whose tmux id is
@1, so a test sees whether the number or the id was used."""

import sys

if "list-panes" in sys.argv:
    print("%2 1\n%6 3")
else:
    sys.exit(1)
