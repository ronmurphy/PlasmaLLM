#!/usr/bin/env bash
# Starts the "Next" copy of Plasma LLM (this worktree) beside the usual window,
# with the newest Claude adapter. It has its own settings and tabs
# (~/.config/plasmallm/next.conf, made on the first run from the usual window's
# settings, without its tabs), and phone access on another port (8767), so the
# two windows don't clash. Chats, the journal and the to-do lists are shared;
# the agents' notes aren't (agent-notes-next.json), so a note goes to the tabs
# of the window it was sent in.
#
# The adapter is the one installed for it, apart from the usual one:
#   npm install --prefix ~/.local/share/plasmallm-next/adapter @agentclientprotocol/claude-agent-acp@latest
# ADAPTER=… or CONFIG=… pick others. Arguments are passed on, as with run.sh.
set -euo pipefail

cd "$(dirname "$0")/.."
ADAPTER="${ADAPTER:-$HOME/.local/share/plasmallm-next/adapter/node_modules/.bin/claude-agent-acp}"
CONFIG="${CONFIG:-$HOME/.config/plasmallm/next.conf}"
USUAL="$HOME/.config/plasmallm/plasmallm-preview.conf"

if [[ ! -x "$ADAPTER" ]]; then
    echo "No adapter at $ADAPTER (see the top of this script to install one)." >&2
    exit 1
fi
if [[ ! -f "$CONFIG" ]]; then
    mkdir -p "$(dirname "$CONFIG")"
    # The usual settings, without the window's tabs and size, then this copy's own.
    if [[ -f "$USUAL" ]]; then
        awk '/^\[/{skip = ($0 == "[Window]")} !skip' "$USUAL" \
            | grep -v -E '^(agentCommand|phonePort)=' > "$CONFIG"
    fi
    if ! grep -q '^\[%General\]' "$CONFIG" 2>/dev/null; then
        printf '[%%General]\n' >> "$CONFIG"
    fi
    # Into [%General], right under its heading.
    sed -i "/^\[%General\]$/a agentCommand=$ADAPTER\nphonePort=8767" "$CONFIG"
fi
VERSION=$(grep -m1 '"version"' "$(dirname "$(readlink -f "$ADAPTER")")/../package.json" 2>/dev/null | tr -dc '0-9.' || true)
echo "Plasma LLM Next: settings in $CONFIG, Claude's adapter ${VERSION:-(version unknown)}" >&2
exec env BUILD_DIR=build scripts/run.sh --config "$CONFIG" "$@"
