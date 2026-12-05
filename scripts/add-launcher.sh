#!/usr/bin/env bash
# Adds "Plasma LLM" to your application launcher (for your user only). It runs
# scripts/run.sh from this folder, so it always starts the latest code.
# Remove it again with: rm ~/.local/share/applications/plasmallm-preview.desktop
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "$DEST"

cat > "$DEST/plasmallm-preview.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Plasma LLM
GenericName=Coding Agent Chat
Comment=Chat with a coding agent (Claude over ACP)
Icon=dialog-messages
Exec="$ROOT/scripts/run.sh"
Terminal=false
Categories=Development;
StartupWMClass=plasmallm-preview
EOF

echo "Added $DEST/plasmallm-preview.desktop"
command -v update-desktop-database >/dev/null && update-desktop-database "$DEST" 2>/dev/null || true
