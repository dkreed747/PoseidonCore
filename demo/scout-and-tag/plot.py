"""Draws the flight that fly.sh recorded: plot.py <folder>"""
import csv
import math
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import yaml

INK, MUTED, GRID = "#191919", "#666666", "#e4e4e4"
CHASER, *SCOUTS = "#f47230", "#257de0", "#00b894", "#f2a600", "#8a63d2"
CONTACT = "detector.contact.position"

folder = Path(sys.argv[1])
with open(Path(__file__).with_name("chaser.yaml")) as file:
    zero = yaml.safe_load(file)["sim"]["geo_origin"]


def metres(row, key):
    if not row[f"{key}.latitude"]:
        return math.nan, math.nan
    north, east = (float(row[f"{key}.{name}"]) - zero[name] for name in ("latitude", "longitude"))
    return east * 111195 * math.cos(math.radians(zero["latitude"])), north * 111195


plt.rcParams.update({"font.size": 10, "text.color": INK, "axes.labelcolor": MUTED,
                     "axes.edgecolor": GRID, "xtick.color": MUTED, "ytick.color": MUTED})
fig, chart = plt.subplots(figsize=(7, 7.5), layout="constrained")
colors = {path.stem: SCOUTS[number % len(SCOUTS)]
          for number, path in enumerate(sorted(folder.glob("scout*.csv")))} | {"chaser": CHASER}
tagged = None
for robot, color in colors.items():
    with open(folder / f"{robot}.csv", newline="") as file:
        rows = list(csv.DictReader(file))
    if not rows:
        continue
    seen = [metres(row, CONTACT) for row in rows]
    chart.plot(*zip(*seen), color=INK, linewidth=5, alpha=0.25, label="target, where a robot saw it",
               solid_capstyle="round")
    track = [metres(row, "nav.geo_position") for row in rows]
    chart.plot(*zip(*track), color=color, linewidth=2, label=robot)
    chart.plot(*track[0], marker="o", color=color, markersize=8, markeredgecolor="white")
    if robot == "chaser":
        tagged = next((at for row, at in zip(rows, track)
                       if (row["tree"], row["behavior"]) == ("mission", "LocalMoveToWaypoint")), None)
        if tagged:
            chart.plot(*tagged, marker="*", color=INK, markersize=16, markeredgecolor="white",
                       linestyle="none", label="tag", zorder=20)

handles, labels = chart.get_legend_handles_labels()
unique = dict(zip(labels, handles))
chart.legend(unique.values(), unique.keys(), frameon=False, loc="best")
chart.set_aspect("equal", adjustable="datalim")
chart.set(xlabel="East of the chaser's start (m)", ylabel="North of the chaser's start (m)")
chart.set_title("Scouts find a target, and the chaser tags it" if tagged else "No tag", loc="left", fontweight="bold")
chart.grid(color=GRID, linewidth=0.8)
chart.set_axisbelow(True)
chart.spines[["top", "right"]].set_visible(False)
fig.savefig(folder / "track.png", dpi=160)
print(f"track picture in {folder / 'track.png'}")
