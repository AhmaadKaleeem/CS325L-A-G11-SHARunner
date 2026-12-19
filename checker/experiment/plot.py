"""EXP-02 graphs from exp02's CSV, as SVG with only the standard library.

Usage: plot.py <exp02.csv> <output directory>
"""

import csv
import sys
from pathlib import Path

PATTERNS = {"full": "Every test run", "failfast": "Stop at first failure",
            "popular": "One problem popular", "random": "Random files (control)"}
SERIES = {"FIFO": "#257de0", "LRU": "#f47230"}
INK, MUTED, GRID, AXIS = "#191919", "#666666", "#e7e7e7", "#c2c2c2"
W, H, LEFT, TOP = 330, 190, 56, 92  # plot panel size and origin
GAP_X, GAP_Y = 80, 70


def text(x, y, value, size=12, colour=MUTED, anchor="middle", extra=""):
    return (f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{colour}" '
            f'text-anchor="{anchor}" {extra}>{value}</text>')


def line(points, colour, width=2):
    path = " ".join(f"{x:.1f},{y:.1f}" for x, y in points)
    return (f'<polyline points="{path}" fill="none" stroke="{colour}" stroke-width="{width}" '
            'stroke-linejoin="round" stroke-linecap="round"/>')


def figure(rows, title, unit, series, limits, ticks, band=None):
    """Four panels (one per access pattern) sharing one y scale."""
    width, height = LEFT + 2 * W + GAP_X + 30, TOP + 2 * H + GAP_Y + 50
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
           f'viewBox="0 0 {width} {height}" font-family="system-ui, Segoe UI, sans-serif">',
           f'<rect width="{width}" height="{height}" fill="#ffffff"/>',
           text(LEFT, 28, title, 16, INK, "start"), text(LEFT, 46, unit, 12, MUTED, "start")]
    if len(series) > 1:
        for i, (name, colour, _) in enumerate(series):
            x = LEFT + i * 80
            out.append(line([(x, 62), (x + 18, 62)], colour))
            out.append(text(x + 24, 66, name, 12, INK, "start"))
    low, high = limits
    for index, (pattern, heading) in enumerate(PATTERNS.items()):
        ox = LEFT + (index % 2) * (W + GAP_X)
        oy = TOP + (index // 2) * (H + GAP_Y)
        data = [r for r in rows if r["pattern"] == pattern]

        def at(k, value):
            return ox + (k - 2) / 30 * W, oy + H - (value - low) / (high - low) * H

        out.append(text(ox, oy - 8, heading, 13, INK, "start"))
        for tick in ticks:
            y = at(2, tick)[1]
            out.append(line([(ox, y), (ox + W, y)], AXIS if tick == 0 else GRID, 1))
            out.append(text(ox - 8, y + 4, f"{tick:g}", anchor="end"))
        for k in (2, 8, 16, 24, 32):
            out.append(text(at(k, low)[0], oy + H + 16, str(k)))
        out.append(text(ox + W / 2, oy + H + 34, "cache slots"))
        if band:
            points = [at(int(r["slots"]), float(r[band[1]])) for r in data]
            points += [at(int(r["slots"]), float(r[band[0]])) for r in reversed(data)]
            shape = " ".join(f"{x:.1f},{y:.1f}" for x, y in points)
            out.append(f'<polygon points="{shape}" fill="{series[0][1]}" opacity="0.15"/>')
        for _, colour, column in series:
            out.append(line([at(int(r["slots"]), float(r[column])) for r in data], colour))
    out.append("</svg>")
    return "\n".join(out) + "\n"


def main():
    rows = list(csv.DictReader(Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()))
    target = Path(sys.argv[2])
    target.mkdir(parents=True, exist_ok=True)
    both = [(name, colour, f"{name.lower()}_hit_pct") for name, colour in SERIES.items()]
    charts = {
        "hit_ratio.svg": figure(rows, "Hit ratio by cache size", "percent of accesses served from the cache",
                                both, (0, 100), range(0, 101, 20)),
        "misses.svg": figure(rows, "Page faults (cache misses) by cache size",
                             "misses in 12,000 accesses, mean of 10 traces",
                             [(n, c, f"{n.lower()}_misses") for n, c in SERIES.items()],
                             (0, 12000), range(0, 12001, 3000)),
        "lru_minus_fifo.svg": figure(rows, "How much LRU gains over FIFO on the same trace",
                                     "hit ratio difference in percentage points: mean, with min to max of 10 traces",
                                     [("LRU minus FIFO", SERIES["FIFO"], "lru_minus_fifo_pts")],
                                     (-2, 6), range(-2, 7, 2), ("lru_minus_fifo_min", "lru_minus_fifo_max")),
    }
    for name, svg in charts.items():
        (target / name).write_text(svg, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
