#!/usr/bin/env python3
"""Draws the README's chart of what Plasma LLM's token savers save, as two
SVGs (light and dark): docs/images/token-savings-light.svg and -dark.svg.

    python3 scripts/token_savings_chart.py

The numbers are worked out from Anthropic's published price multipliers for
Claude Opus 5.5 (cache reads 0.05x the input price, 5-minute cache writes
1.25x) and the app's defaults (compacting at 250k, about 15k after it;
Claude's own point near 1M less about 33k). They are what one request's
input costs, not a measurement: change the numbers below when prices change.
The colours are the dataviz reference palette's first two slots, checked for
colour-blind separation and contrast on both surfaces.
"""

import os

READ, WRITE = 0.05, 1.25  # Claude Opus 5.5: cache read, 5-minute cache write
AFTER = 15  # thousand tokens after a compaction
OURS, THEIRS = 250, 1000 - 33  # where the chat is compacted (thousand tokens)

SCENARIOS = [
    ("The next message after a pause,", "on a 150k-token chat",
     150 * WRITE, 150 * READ, "cache gone cold", "cache kept warm"),
    ("Switching model or effort,", "on a 200k-token chat",
     200 * WRITE, AFTER * WRITE, "mid-chat", "at the next compaction"),
    ("An average message,", "between two compactions",
     (AFTER + THEIRS) / 2 * READ, (AFTER + OURS) / 2 * READ, "compacted near 1M", "compacted at 250k"),
]

THEMES = {
    "light": {"surface": "#fcfcfb", "text": "#0b0b0b", "muted": "#52514e", "rule": "#d6d5d0",
              "without": "#eb6834", "with": "#2a78d6"},
    "dark": {"surface": "#1a1a19", "text": "#f0efec", "muted": "#c3c2b7", "rule": "#3a3a37",
             "without": "#d95926", "with": "#3987e5"},
}

WIDTH, LEFT, RIGHT = 760, 250, 170
BAR, GAP, GROUP = 18, 2, 34


def bar(x, y, length, colour):
    """A bar anchored at x, its end rounded (4 px)."""
    r = min(4, length / 2)
    return (f'<path d="M{x},{y} h{length - r:.1f} a{r},{r} 0 0 1 {r},{r} v{BAR - 2 * r} '
            f'a{r},{r} 0 0 1 {-r},{r} h{-(length - r):.1f} z" fill="{colour}"/>')


def k(value):
    return f"{value:.1f}".rstrip("0").rstrip(".") + "k"


def esc(text):
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def chart(theme):
    t = THEMES[theme]
    top = 104
    height = top + len(SCENARIOS) * (2 * BAR + GAP + GROUP) - GROUP + 56
    biggest = max(max(s[2], s[3]) for s in SCENARIOS)
    scale = (WIDTH - LEFT - RIGHT) / biggest
    font = 'font-family="system-ui, -apple-system, Segoe UI, Noto Sans, sans-serif"'
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{WIDTH}" height="{height}" viewBox="0 0 {WIDTH} {height}" '
           f'role="img" aria-labelledby="title desc" {font}>',
           '<title id="title">What one request costs, with and without Plasma LLM</title>',
           '<desc id="desc">' + esc("; ".join(f"{a} {b}: {k(w)} without ({wl}), {k(p)} with Plasma LLM ({pl})"
                                         for a, b, w, p, wl, pl in SCENARIOS)) + '</desc>',
           f'<rect width="{WIDTH}" height="{height}" rx="8" fill="{t["surface"]}"/>',
           f'<text x="24" y="36" font-size="18" font-weight="600" fill="{t["text"]}">What one request costs</text>',
           f'<text x="24" y="58" font-size="13" fill="{t["muted"]}">Its input on Claude Opus 5.5, in thousands of tokens '
           'at the normal input price (fewer is better)</text>']
    # The legend.
    for i, (key, label) in enumerate((("without", "Without"), ("with", "With Plasma LLM"))):
        x = 24 + i * 120
        out.append(f'<rect x="{x}" y="74" width="12" height="12" rx="2" fill="{t[key]}"/>')
        out.append(f'<text x="{x + 18}" y="84" font-size="13" fill="{t["text"]}">{label}</text>')
    y = top
    for first, second, without, with_, why_without, why_with in SCENARIOS:
        out.append(f'<text x="24" y="{y + 15}" font-size="13" fill="{t["text"]}">{esc(first)}</text>')
        out.append(f'<text x="24" y="{y + 33}" font-size="13" fill="{t["muted"]}">{esc(second)}</text>')
        for value, key, why, row in ((without, "without", why_without, 0), (with_, "with", why_with, 1)):
            by = y + row * (BAR + GAP)
            length = max(value * scale, 3)
            out.append(bar(LEFT, by, length, t[key]))
            out.append(f'<text x="{LEFT + length + 8:.1f}" y="{by + 13}" font-size="12" fill="{t["text"]}">'
                       f'<tspan font-weight="600">{k(value)}</tspan>'
                       f'<tspan dx="6" fill="{t["muted"]}">{esc(why)}</tspan></text>')
        y += 2 * BAR + GAP + GROUP
    out.append(f'<line x1="{LEFT}" y1="{top - 8}" x2="{LEFT}" y2="{y - GROUP + 8}" stroke="{t["rule"]}" stroke-width="1"/>')
    out.append(f'<text x="24" y="{height - 16}" font-size="11" fill="{t["muted"]}">Worked out from Anthropic\'s published '
               'prices (cache reads 0.05×, cache writes 1.25×) and the app\'s defaults; not a measurement.</text>')
    out.append('</svg>')
    return "\n".join(out) + "\n"


def main():
    folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "images")
    os.makedirs(folder, exist_ok=True)
    for theme in THEMES:
        with open(os.path.join(folder, f"token-savings-{theme}.svg"), "w") as f:
            f.write(chart(theme))
    for first, second, without, with_, _, _ in SCENARIOS:
        print(f"{first} {second}: {k(without)} -> {k(with_)} ({100 * (1 - with_ / without):.0f}% less)")


if __name__ == "__main__":
    main()
