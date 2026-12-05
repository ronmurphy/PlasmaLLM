#!/usr/bin/env bash
# Takes the README's screenshots: the window headless, with the mock agent's
# demo turn (MOCK_DEMO, tests/mock_agent.py) on a small weather-cli project,
# and two more project tabs beside it. Each shot starts from a fresh copy.
#
#   scripts/readme_screenshots.sh [SIDE_TAB:NAME ...]
#   scripts/readme_screenshots.sh changes:chat-changes plan:chat-plan
#
# Saves docs/images/NAME.png. With KDE, your colour scheme is used
# (~/.config/kdeglobals). Needs build/bin/plasmallm-preview and git.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ $# -gt 0 ] || set -- changes:chat-changes plan:chat-plan
OUT=$ROOT/docs/images
mkdir -p "$OUT"
PROMPT="Add a --units option so I can see the forecast in Fahrenheit, with a test."

project() {
    local dir=$1/weather-cli
    mkdir -p "$dir/tests"
    cat > "$dir/weather.py" <<'EOF'
"""A small command-line weather report."""
import argparse

FORECAST = {
    "Oslo": [("Mon", 4), ("Tue", 6), ("Wed", 3)],
    "Lisbon": [("Mon", 18), ("Tue", 20), ("Wed", 21)],
}


def report(city):
    days = FORECAST[city]
    return "\n".join(f"{day}: {temp} °C" for day, temp in days)


def main():
    parser = argparse.ArgumentParser(description="Show a city's forecast.")
    parser.add_argument("city", choices=sorted(FORECAST))
    args = parser.parse_args()
    print(report(args.city))


if __name__ == "__main__":
    main()
EOF
    cat > "$dir/tests/test_weather.py" <<'EOF'
from weather import report


def test_oslo():
    assert report("Oslo").splitlines()[0] == "Mon: 4 °C"


def test_lisbon():
    assert "Wed: 21 °C" in report("Lisbon")


def test_three_days():
    assert len(report("Oslo").splitlines()) == 3
EOF
    printf '# weather-cli\n\nA small command-line weather report.\n\n    python3 weather.py Oslo\n' > "$dir/README.md"
    git -C "$dir" init -q
    git -C "$dir" add -A
    git -C "$dir" -c user.name=Demo -c user.email=demo@example.com commit -qm "A weather report"
    # Its journal (src/journal.cpp's layout), from yesterday and this morning.
    local journal yesterday today chat=3f2a9c1e-7b4d-4e0a-9c61-5d8e2b7f4a10
    journal=$1/data/plasmallm/journal/weather-cli-$(git -C "$dir" rev-list --max-parents=0 HEAD | cut -c1-8)
    yesterday=$(date -d yesterday +%F)
    today=$(date +%F)
    mkdir -p "$journal"
    echo "$dir" > "$journal/folders.txt"
    cat > "$journal/$yesterday.md" <<EOF
# weather-cli's journal, $yesterday

## 16:40 · tab weather-cli · Claude Agent · chat $chat

**The report works: three days for Oslo and Lisbon.**
- \`weather.py\` prints a city's forecast from \`FORECAST\`: \`python3 weather.py Oslo\`.
- Checked with \`python3 -m pytest -q\`: 3 tests pass.
- **Next:** the user wants Fahrenheit too ("as an option, keep Celsius"), then more cities.
EOF
    cat > "$journal/$today.md" <<EOF
# weather-cli's journal, $today

## 09:15 · tab weather-cli · Claude Agent · chat $chat

**Picked up after the compaction: Fahrenheit next.**
- The plan: one \`to_units()\` helper that \`report()\` goes through, a \`--units c|f\` flag in \`main()\`, and a test that 20 °C shows as 68 °F.
- Not started yet; the user asked to see the plan first.
EOF
    # The other tabs: projects of their own.
    for other in recipe-site budget-app; do
        mkdir -p "$1/$other"
        printf '# %s\n' "$other" > "$1/$other/README.md"
    done
}

for shot in "$@"; do
    tab=${shot%%:*}
    name=${shot#*:}
    WORK=$(mktemp -d "${TMPDIR:-/tmp}/plasmallm-shots.XXXXXX")
    project "$WORK"
    mkdir -p "$WORK/config"
    [ -f "$HOME/.config/kdeglobals" ] && cp "$HOME/.config/kdeglobals" "$WORK/config/"
    tabs=$(printf '[{"folder":"%s","chatId":""},{"folder":"%s","chatId":""},{"folder":"%s","chatId":""}]' \
        "$WORK/weather-cli" "$WORK/recipe-site" "$WORK/budget-app")
    printf '[%%General]\nautoStart=true\nresumeLastChat=false\nshowAnimations=false\nnotifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=true\n\n[Window]\ntabs=%s\n' \
        "$(python3 -c 'import json, sys; print(json.dumps(sys.argv[1]))' "$tabs")" > "$WORK/preview.conf"
    WORK=$WORK SIZE=${SIZE:-1400x900} MOCK_DEMO=1 QT_QPA_PLATFORMTHEME=${QT_QPA_PLATFORMTHEME:-kde} \
        "$ROOT/tests/headless.sh" --cwd "$WORK/weather-cli" --prompt "$PROMPT" --auto-approve allow \
        --side-tab "$tab" --screenshot "$OUT/$name.png"
    if [ -z "${KEEP:-}" ]; then
        rm -rf "$WORK"
    else
        echo "kept $WORK"
    fi
done
