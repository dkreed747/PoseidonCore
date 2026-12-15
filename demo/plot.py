"""Draws a track recorded by poseidon-core: plot.py <mission.yaml> <track.csv> <picture.png>"""
import csv
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import yaml

INK, MUTED, GRID = "#191919", "#666666", "#e4e4e4"
COLORS = ["#257de0", "#f47230", "#00b894", "#f2a600"]  # one per behavior, in order of first use

mission_path, track_path, picture_path = sys.argv[1:]
with open(track_path, newline="") as file:
    rows = list(csv.DictReader(file))
if not rows:
    sys.exit(f"{track_path} has no track")
time, north, east, depth = ([float(row[name]) for row in rows] for name in ("time", "north", "east", "depth"))
behaviors = list(dict.fromkeys(row["behavior"] for row in rows))

plt.rcParams.update({"font.size": 10, "text.color": INK, "axes.labelcolor": MUTED,
                     "axes.edgecolor": GRID, "xtick.color": MUTED, "ytick.color": MUTED})
fig, (chart, profile) = plt.subplots(2, 1, figsize=(8, 9.5), height_ratios=[4, 1], layout="constrained")


def draw_plan(node):
    """Marks what the mission asked for: each node's target point or its area."""
    ports = node.get("ports", {})
    for port in ("target", "center"):
        if port in ports:
            point_north, point_east = ports[port][:2]
            chart.plot(point_east, point_north, marker="+", color=MUTED, markersize=9, linestyle="none")
            if "radius" in ports:
                chart.add_patch(plt.Circle((point_east, point_north), ports["radius"], fill=False,
                                           edgecolor=MUTED, linestyle=(0, (4, 3)), linewidth=1))
            chart.annotate(node["type"], (point_east, point_north + ports.get("radius", 0)),
                           xytext=(0, 6), textcoords="offset points", ha="center", color=MUTED,
                           bbox={"facecolor": "white", "edgecolor": "none", "alpha": 0.8, "pad": 1})
    for child in node.get("children", []):
        draw_plan(child)


with open(mission_path) as file:
    mission = yaml.safe_load(file)
draw_plan(mission["root"])

# One line per stretch of one behavior. Each starts on the last point of the one before.
start = 0
for end in range(1, len(rows) + 1):
    if end == len(rows) or rows[end]["behavior"] != rows[start]["behavior"]:
        name = rows[start]["behavior"]
        color = COLORS[behaviors.index(name) % len(COLORS)]
        span = slice(max(start - 1, 0), end)
        chart.plot(east[span], north[span], color=color, linewidth=2, label=name, solid_capstyle="round")
        profile.plot(time[span], depth[span], color=color, linewidth=2, solid_capstyle="round")
        start = end
for label, index, marker, side in (("start", 0, "o", "left"), ("end", -1, "s", "right")):
    chart.plot(east[index], north[index], marker=marker, color=INK, markersize=7,
               markeredgecolor="white", markeredgewidth=2, linestyle="none")
    chart.annotate(label, (east[index], north[index]), xytext=(8 if side == "left" else -8, -4),
                   textcoords="offset points", ha=side)

chart.set_aspect("equal", adjustable="datalim")
chart.set(xlabel="East (m)", ylabel="North (m)")
chart.set_title(f"Mission \"{mission['tree']}\": {time[-1]:.0f} s in the simulator", loc="left", fontweight="bold")
handles, labels = chart.get_legend_handles_labels()
unique = dict(zip(labels, handles))
chart.legend(unique.values(), unique.keys(), frameon=False, loc="best")
profile.invert_yaxis()
profile.set(xlabel="Time (s)", ylabel="Depth (m)")
for axes in (chart, profile):
    axes.grid(color=GRID, linewidth=0.8)
    axes.set_axisbelow(True)
    axes.spines[["top", "right"]].set_visible(False)
fig.savefig(picture_path, dpi=160)
print(f"track picture in {picture_path}")
