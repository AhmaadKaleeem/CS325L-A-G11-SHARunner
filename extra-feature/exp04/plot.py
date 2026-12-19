"""Make summary.csv and cleanup.svg from trials.csv. Usage: python3 plot.py results/wsl-run"""
import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

out = Path(sys.argv[1])
groups = defaultdict(list)
rows = list(csv.DictReader(open(out / "trials.csv")))
for r in rows:
    groups[(int(r["stubborn"]), int(r["depth"]), int(r["spawned"]))].append(r)

with open(out / "summary.csv", "w", newline="") as handle:
    w = csv.writer(handle)
    w.writerow(["stubborn", "depth", "spawned", "trials", "median_ms", "max_ms", "all_cleaned", "reaped_min", "left_after_max"])
    for key in sorted(groups):
        g = groups[key]
        lat = [float(r["latency_ms"]) for r in g]
        w.writerow([*key, len(g), f"{statistics.median(lat):.1f}", f"{max(lat):.1f}",
                    all(r["status"] == "CLEANED" and r["remaining"] == "0" for r in g),
                    min(int(r["reaped"]) for r in g), max(int(r["left_after"]) for r in g)])

sizes = sorted({k[2] for k in groups})
W, H, L, R, T, B = 640, 360, 70, 20, 20, 60
top = max(float(r["latency_ms"]) for r in rows)
top = (int(top / 100) + 1) * 100
x = lambda n: L + (W - L - R) * sizes.index(n) / (len(sizes) - 1)
y = lambda v: T + (H - T - B) * (1 - v / top)
svg = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" font-family="Times, serif" font-size="12">',
       f'<rect width="{W}" height="{H}" fill="white"/>',
       f'<line x1="{L}" y1="{T}" x2="{L}" y2="{H-B}" stroke="black"/><line x1="{L}" y1="{H-B}" x2="{W-R}" y2="{H-B}" stroke="black"/>']
for v in range(0, top + 1, 100):
    svg.append(f'<line x1="{L-4}" y1="{y(v)}" x2="{L}" y2="{y(v)}" stroke="black"/><text x="{L-8}" y="{y(v)+4}" text-anchor="end">{v}</text>')
for n in sizes:
    svg.append(f'<line x1="{x(n)}" y1="{H-B}" x2="{x(n)}" y2="{H-B+4}" stroke="black"/><text x="{x(n)}" y="{H-B+18}" text-anchor="middle">{n}</text>')
svg.append(f'<text x="{(L+W-R)/2}" y="{H-24}" text-anchor="middle">Spawned processes</text>')
svg.append(f'<text transform="translate(16,{(T+H-B)/2}) rotate(-90)" text-anchor="middle">Median cleanup time (ms)</text>')
styles = {(0, 1): ("", "polite, depth 1"), (0, 8): ("2,3", "polite, depth 8"),
          (1, 1): ("", "stubborn, depth 1"), (1, 8): ("2,3", "stubborn, depth 8")}
for i, ((stub, depth), (dash, label)) in enumerate(styles.items()):
    pts = [(x(n), y(statistics.median(float(r["latency_ms"]) for r in groups[(stub, depth, n)])))
           for n in sizes if (stub, depth, n) in groups]
    d = ' stroke-dasharray="%s"' % dash if dash else ""
    fill = "black" if stub else "white"
    svg.append('<polyline fill="none" stroke="black"%s points="%s"/>' % (d, " ".join(f"{a:.1f},{b:.1f}" for a, b in pts)))
    for a, b in pts:
        svg.append(f'<circle cx="{a:.1f}" cy="{b:.1f}" r="3" fill="{fill}" stroke="black"/>')
    ly = 150 + 16 * i
    svg.append(f'<line x1="{W-210}" y1="{ly}" x2="{W-180}" y2="{ly}" stroke="black"{d}/><circle cx="{W-195}" cy="{ly}" r="3" fill="{fill}" stroke="black"/>'
               f'<text x="{W-172}" y="{ly+4}">{label}</text>')
svg.append("</svg>")
(out / "cleanup.svg").write_text("\n".join(svg))
