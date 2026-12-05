#!/usr/bin/env python3
"""A day of Plasma LLM's token log (~/.local/share/plasmallm/tokens/DAY.jsonl) as a chart and a summary.

    python3 scripts/token_day_chart.py [DAY] [--since HH:MM] [--until HH:MM] [--out FILE.png] [--rename OLD=NEW ...]

DAY is YYYY-MM-DD (default today); --since and --until leave out other lines
(e.g. ones written by an older build); --out defaults to
~/Downloads/plasmallm-tokens-DAY.png; --rename shows a project under another
name (the README's chart: scripts/token_day_chart.py 2026-12-05 --since 13:20
--until 17:20 --rename OLD=NEW for two of the projects
--out docs/images/token-day-measured.png).

Costs are the log's own (the change in each chat's running total). Two things
are worked out from the token counts, with prices fitted to the day's own lines
(the fit's error is printed; without a good fit they're skipped):
- the first turn of a reopened chat logs only the chat's total (costTotal), so
  its cost is estimated;
- the adapter reports a compaction's cost only with the chat's next turn, so the
  compaction line says 0: its cost is estimated and moved back from that turn
  (newer lines mark that turn with costIncludesCompaction);
- what the same turns would have cost without compacting: each turn reading
  back what the compactions took out, as often as it read the chat, up to
  where Claude compacts by itself (near 1M, less about 33k).
Needs matplotlib and numpy.
"""
import argparse, collections, datetime, json, os, sys
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

SURFACE, INK, INK2, GRID = "#fcfcfb", "#0b0b0b", "#52514e", "#e4e3df"
SERIES = ["#2a78d6", "#eb6834", "#1baf7a", "#eda100", "#e87ba4", "#008300", "#6250d6", "#e34948"]
INPUT_X = 20  # new input against a cache read: Claude Opus 5.5's reads are 0.05x (most models: 0.1x, 10)
CLAUDE_COMPACTS = 1_000_000 - 33_000  # where Claude compacts by itself, as the README's other chart
PARTS = [("Rereading the chat (cache reads)", "#e87ba4"), ("New text in the chat (input, cache writes)", "#008300"),
         ("The agent's writing (output)", "#6250d6")]


def counts(row):
    """[cache reads, cache writes, input, output] over every model of the line."""
    s = np.zeros(4)
    for m in (row.get("models") or {}).values():
        s += [m.get("cacheRead", 0), m.get("cacheWrite", 0), m.get("input", 0), m.get("output", 0)]
    return s


def fit_prices(rows, skip):
    """$/M for (cache read, cache write, output), input taken as INPUT_X cache reads; None if it doesn't fit."""
    use = [r for i, r in enumerate(rows) if r.get("cost") and i not in skip and len(r.get("models") or {}) == 1]
    if len(use) < 6:
        return None, None
    X = np.array([counts(r) for r in use]) / 1e6
    A = np.c_[X[:, 0] + INPUT_X * X[:, 2], X[:, 1], X[:, 3]]
    y = np.array([r["cost"] for r in use])
    p = np.linalg.lstsq(A, y, rcond=None)[0]
    err = float(np.median(np.abs(y - A @ p) / y))
    return (p if err < 0.03 and (p > 0).all() else None), err


def parts_of(c, p):
    """Dollars per part for counts c at prices p."""
    return np.array([c[0] * p[0], c[1] * p[1] + c[2] * INPUT_X * p[0], c[3] * p[2]]) / 1e6


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("day", nargs="?", default=datetime.date.today().isoformat())
    ap.add_argument("--since", default="00:00")
    ap.add_argument("--until", default="24:00")
    ap.add_argument("--out")
    ap.add_argument("--rename", action="append", default=[], metavar="OLD=NEW")
    a = ap.parse_args()
    path = os.path.expanduser(f"~/.local/share/plasmallm/tokens/{a.day}.jsonl")
    out = a.out or os.path.expanduser(f"~/Downloads/plasmallm-tokens-{a.day}.png")
    rows = [json.loads(l) for l in open(path) if l.strip()]
    rows = [r for r in rows if a.since <= r["at"][11:16] < a.until]
    home = os.path.expanduser("~")
    renamed = dict(x.split("=", 1) for x in a.rename)
    base = lambda r: "home folder" if r["project"] == home else os.path.basename(r["project"])
    name = lambda r: renamed.get(base(r), base(r))

    # A compaction line and the chat's next turn that paid for it.
    after, open_comp = {}, {}
    for i, r in enumerate(rows):
        if r["by"] == "compaction" and not r.get("cost") and counts(r).any():
            open_comp[r["chat"]] = i
        elif r["chat"] in open_comp and r.get("cost") is not None:
            after[i] = open_comp.pop(r["chat"])
    prices, err = fit_prices(rows, set(after) | set(after.values()))

    cost = [r.get("cost") or 0.0 for r in rows]
    estimated = 0.0
    if prices is not None:
        for i, r in enumerate(rows):
            if r.get("costTotal") is not None and r.get("cost") is None:
                cost[i] = parts_of(counts(r), prices).sum()
                estimated += cost[i]
        for j, i in after.items():
            moved = min(parts_of(counts(rows[i]), prices).sum(), cost[j])
            cost[i] += moved
            cost[j] -= moved

    by_project = collections.defaultdict(lambda: np.zeros(3))
    by_who = collections.Counter()
    turns = collections.Counter()
    for i, r in enumerate(rows):
        if not cost[i]:
            continue
        if prices is not None:
            split = parts_of(counts(r), prices)
            split = split / split.sum() * cost[i] if split.sum() else np.array([0, 0, cost[i]])
        else:
            split = np.array([0, 0, cost[i]])
        by_project[name(r)] += split
        who = {"person": "you", "note": "a note from another agent", "app": "the app", "compaction": "compactions"}.get(r["by"], r["by"])
        by_who[who] += cost[i]
        turns[who] += 1
    tools = collections.Counter()
    pictures = 0
    for r in rows:
        for t, v in (r.get("tools") or {}).items():
            tools[t.replace("mcp__plasmallm__", "").replace("mcp__", "")] += v.get("chars", 0)
            pictures += v.get("imageTokens", 0)

    # Without compacting: each turn after a compaction reads back what it
    # took out, as many times as the turn read the chat.
    without = 0.0
    if prices is not None:
        removed = collections.Counter()
        for r in rows:
            if r["by"] == "compaction" and r.get("compaction"):
                removed[r["chat"]] += r["compaction"]["before"] - r["compaction"]["after"]
            elif r.get("context") and removed[r["chat"]]:
                reads = counts(r)[0] / r["context"]
                without += reads * (min(r["context"] + removed[r["chat"]], CLAUDE_COMPACTS) - r["context"]) * prices[0] / 1e6
        without -= sum(cost[i] for i in after.values())

    # The summary.
    total = sum(cost)
    span = f", {a.since}–{a.until}" if (a.since, a.until) != ("00:00", "24:00") else ""
    print(f"{a.day}{span}: {len(rows)} lines, ${total:.2f} in all"
          + (f" (${estimated:.2f} of it estimated: reopened chats' first turns)" if estimated else ""))
    if prices is not None:
        print(f"Prices fitted to the log ($/M): cache read {prices[0]:.2f}, cache write {prices[1]:.2f}, "
              f"output {prices[2]:.2f}, input {INPUT_X * prices[0]:.2f}; median error {err * 100:.1f}%")
        if without:
            print(f"Without compacting, the same turns would have cost about ${without:.2f} more "
                  f"(${total + without:.2f} in all), after the compactions' own cost")
        for j, i in after.items():
            print(f"  compaction {rows[i]['at'][11:16]} {name(rows[i])}: ${cost[i]:.2f}, moved back from the turn at {rows[j]['at'][11:16]}")
    else:
        print("No good price fit" + (f" (median error {err * 100:.1f}%)" if err is not None else "") + ": costs as logged, not split.")
    for p, v in sorted(by_project.items(), key=lambda kv: -kv[1].sum()):
        print(f"  {p:14} ${v.sum():7.2f}   " + "  ".join(f"{s.split(' (')[0].lower()} {x / v.sum() * 100:.0f}%" for (s, _), x in zip(PARTS, v)))
    for w, c in by_who.most_common():
        print(f"  started by {w:28} {turns[w]:3} turns  ${c:.2f}")
    print("  tool results: " + ", ".join(f"{t} {c // 1000}k chars" for t, c in tools.most_common(6)) + (f"; pictures {pictures} tokens" if pictures else ""))

    # The chart.
    plt.rcParams.update({"font.size": 10, "axes.edgecolor": GRID, "axes.labelcolor": INK2, "xtick.color": INK2,
                         "ytick.color": INK2, "axes.titlecolor": INK, "axes.titleweight": "bold", "axes.titlesize": 11,
                         "axes.titlelocation": "left", "figure.facecolor": SURFACE, "axes.facecolor": SURFACE})
    fig, ax = plt.subplots(2, 2, figsize=(13, 8.6), gridspec_kw={"hspace": 0.45, "wspace": 0.32})
    fig.suptitle(f"Plasma LLM's token log, {a.day}{span}: ${total:.2f}",
                 x=0.06, ha="left", fontsize=13, fontweight="bold", color=INK)

    # 1. Cost by project, split by what it paid for.
    a1 = ax[0][0]
    names = sorted(by_project, key=lambda k: by_project[k].sum())
    left = np.zeros(len(names))
    for k, (label, color) in enumerate(PARTS):
        vals = np.array([by_project[n][k] for n in names])
        a1.barh(names, vals, left=left, color=color, height=0.55, edgecolor=SURFACE, linewidth=2, label=label)
        left += vals
    for y, v in enumerate(left):
        a1.text(v, y, f"  ${v:.2f}", va="center", color=INK, fontsize=9)
    a1.set_title("Cost by project")
    a1.set_xlim(0, left.max() * 1.18)
    a1.xaxis.set_major_formatter(lambda x, _: f"${x:.0f}")
    a1.legend(loc="lower right", frameon=False, fontsize=8, labelcolor=INK2)

    # 2. Each chat's context through the day, compactions as drops.
    a2 = ax[0][1]
    colors, chats = {}, collections.defaultdict(list)
    for r in rows:
        if r.get("context"):
            t = datetime.datetime.fromisoformat(r["at"])
            if r["by"] == "compaction" and r.get("compaction"):
                chats[r["chat"]].append((t, r["compaction"]["before"], name(r), False))
                chats[r["chat"]].append((t, r["compaction"]["after"], name(r), True))
            else:
                chats[r["chat"]].append((t, r["context"], name(r), False))
    for pts in chats.values():
        p = pts[0][2]
        colors.setdefault(p, SERIES[len(colors) % len(SERIES)])
        xs, ys = [x[0] for x in pts], [x[1] / 1000 for x in pts]
        a2.plot(xs, ys, color=colors[p], linewidth=2, solid_capstyle="round")
        drops = [(x[0], x[1] / 1000) for x in pts if x[3]]
        if drops:
            a2.scatter(*zip(*drops), s=36, color=colors[p], edgecolor=SURFACE, linewidth=2, zorder=3)
    for p, c in colors.items():
        a2.plot([], [], color=c, linewidth=2, label=p)
    a2.scatter([], [], s=36, color=INK2, label="after a compaction")
    a2.set_title("Context of each chat (thousands of tokens)")
    a2.xaxis.set_major_formatter(matplotlib.dates.DateFormatter("%H:%M"))
    a2.legend(frameon=False, fontsize=8, labelcolor=INK2, ncol=2)

    # 3. Who started the turns.
    a3 = ax[1][0]
    whos = [w for w, _ in sorted(by_who.items(), key=lambda kv: kv[1])]
    a3.barh(whos, [by_who[w] for w in whos], color=SERIES[0], height=0.55)
    for y, w in enumerate(whos):
        a3.text(by_who[w], y, f"  ${by_who[w]:.2f}, {turns[w]} turns", va="center", color=INK, fontsize=9)
    a3.set_title("Cost by who started the turn")
    a3.set_xlim(0, max(by_who.values()) * 1.35)
    a3.xaxis.set_major_formatter(lambda x, _: f"${x:.0f}")

    # 4. Tool results.
    a4 = ax[1][1]
    top = tools.most_common(8)
    rest = sum(tools.values()) - sum(c for _, c in top)
    if rest:
        top.append(("other tools", rest))
    top.reverse()
    a4.barh([t for t, _ in top], [c / 1000 for _, c in top], color=SERIES[0], height=0.55)
    for y, (_, c) in enumerate(top):
        a4.text(c / 1000, y, f"  {c / 1000:.0f}k", va="center", color=INK, fontsize=9)
    a4.set_title("Tool results (thousands of characters, about 4 per token)")
    a4.set_xlim(0, max(c for _, c in top) / 1000 * 1.15)

    for axis in (a1, a2, a3, a4):
        axis.grid(axis="x", color=GRID, linewidth=0.8)
        axis.set_axisbelow(True)
        for side in ("top", "right"):
            axis.spines[side].set_visible(False)
    fig.text(0.06, 0.015, "Costs are the log's own. Reopened chats' first turns and compactions are estimated from their token "
             "counts, with prices fitted to the log" + (f" (median error {err * 100:.1f}%)." if prices is not None else "."),
             color=INK2, fontsize=8)
    fig.savefig(out, dpi=110, bbox_inches="tight", facecolor=SURFACE)
    print(f"Chart: {out}")


if __name__ == "__main__":
    main()
