#!/usr/bin/env bash
# Runs the preview window headless (offscreen) against the mock agent, in a
# throwaway home with its own settings, chats and caches, so a test run never
# touches your settings or chats. Desktop screenshots come from
# tests/fake_screenshot.sh.
#
#   tests/headless.sh [preview options...]
#   tests/headless.sh --prompt "hello" --auto-approve allow --screenshot "$PWD/shot.png"
#
# Give file paths as absolute paths (the script runs from the repo root).
# Environment:
#   WORK     folder for the run (default: a new temporary one); a second run
#            with the same WORK keeps its settings and the mock agent's chats
#   TIMEOUT  seconds before the window is stopped (default 40)
#   SIZE     window size (default 1300x860)
# The project folder is $WORK/project (a few sample files); the window's
# output goes to $WORK/preview.log, whose path is printed at the end.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-$(mktemp -d "${TMPDIR:-/tmp}/plasmallm-headless.XXXXXX")}
mkdir -p "$WORK"/home "$WORK"/data "$WORK"/config "$WORK"/cache

PROJECT=$WORK/project
if [ ! -d "$PROJECT" ]; then
    mkdir -p "$PROJECT"/src "$PROJECT"/docs "$PROJECT"/assets
    printf '# Test project\n\nA small project for headless runs.\n' > "$PROJECT/README.md"
    printf 'def greet(name):\n    return f"Hello, {name}!"\n' > "$PROJECT/hello.py"
    printf '#include <cstdio>\n\nint main()\n{\n    std::puts("hello");\n}\n' > "$PROJECT/src/main.cpp"
    printf '# Notes\n\n- [ ] Something to do\n' > "$PROJECT/docs/notes.md"
    if command -v magick >/dev/null; then
        magick -size 64x64 gradient:steelblue-navy "$PROJECT/assets/icon.png"
    fi
fi
if [ ! -f "$WORK/preview.conf" ]; then
    printf '[%%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n' > "$WORK/preview.conf"
fi

cd "$ROOT"
status=0
env HOME="$WORK/home" XDG_DATA_HOME="$WORK/data" XDG_CONFIG_HOME="$WORK/config" XDG_CACHE_HOME="$WORK/cache" \
    MOCK_ACP_STORE="$WORK/store.json" \
    QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QT_FORCE_STDERR_LOGGING=1 \
    PLASMALLM_SCREENSHOT_COMMAND="${PLASMALLM_SCREENSHOT_COMMAND:-$ROOT/tests/fake_screenshot.sh %f}" \
    timeout "${TIMEOUT:-40}" build/bin/plasmallm-preview --config "$WORK/preview.conf" --cwd "$PROJECT" \
    --command "python3 $ROOT/tests/mock_agent.py" --size "${SIZE:-1300x860}" "$@" \
    > "$WORK/preview.log" 2>&1 || status=$?
echo "exit $status; log: $WORK/preview.log"
exit "$status"
