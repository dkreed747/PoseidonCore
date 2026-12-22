"""Draws a track recorded by poseidon-core:
plot.py <flown.yaml> <track.csv> <picture.png> [<platform.yaml>]"""
import csv
import math
import os
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import yaml

INK, MUTED, GRID = "#191919", "#666666", "#e4e4e4"
COLORS = ["#257de0", "#f47230", "#00b894", "#f2a600"]  # one per behavior, in order of first use
PAYLOAD = {"color": "#8a63d2", "alpha": 0.25, "linewidth": 0}

mission_path, track_path, picture_path, *platform_path = sys.argv[1:]
with open(mission_path) as file:
    mission = yaml.safe_load(file)
with open(track_path, newline="") as file:
    rows = list(csv.DictReader(file))
if not rows:
    sys.exit(f"{track_path} has no track")
COLUMNS = ("time", "nav.position.north", "nav.position.east")
if any(name not in rows[0] for name in COLUMNS):
    sys.exit(f"{track_path} has no position: the platform file needs "
             "core: { track: [nav.position] }, and nav.depth in the list for the depth chart")
rows = [row for row in rows if row["nav.position.north"]]  # a key without a value has empty cells
if not rows:
    sys.exit(f"{track_path} has no position: nav.position never had a value")
time, north, east = ([float(row[name]) for row in rows] for name in COLUMNS)
# A surface vehicle has none, and its picture no depth chart.
depth = [float(row["nav.depth"] or "nan") for row in rows] if "nav.depth" in rows[0] else None
behaviors = list(dict.fromkeys(row["behavior"] for row in rows))


def flat(node):
    """The mission's nodes by id, which is depth-first order. Without the ports that are bound to a
    key, whose value the mission does not say."""
    node["ports"] = {name: value for name, value in node.get("ports", {}).items()
                     if not str(value).startswith("$")}
    return [node] + [each for child in node.get("children", []) for each in flat(child)]


nodes = flat(mission["root"])
zero = None  # where on the Earth the local frame's zero is
if platform_path:  # the fallback tree's ids go on from the mission's
    with open(platform_path[0]) as file:
        platform = yaml.safe_load(file)
    zero = (platform.get("sim") or {}).get("geo_origin")
    fallback = platform.get("core", {}).get("fallback")
    if fallback:
        with open(os.path.join(os.path.dirname(platform_path[0]), fallback)) as file:
            home = flat(yaml.safe_load(file)["root"])
        # A subtree in it was flown as the nodes it stands for, which the file does not have. Then
        # the ids are not the file's, and its targets are not drawn.
        flown = {int(row["node"]): row["behavior"] for row in rows if row["behavior"]}
        if all(node < len(nodes + home) and (nodes + home)[node]["type"] == name
               for node, name in flown.items()):
            nodes += home
plt.rcParams.update({"font.size": 10, "text.color": INK, "axes.labelcolor": MUTED,
                     "axes.edgecolor": GRID, "xtick.color": MUTED, "ytick.color": MUTED})
heights = [4, 1.4, 1] if depth else [4, 1.4]
fig, (chart, *timelines) = plt.subplots(
    len(heights), 1, figsize=(8, 1.875 * sum(heights)), height_ratios=heights,
    layout="constrained")
ranges = timelines[0]

# The place a node is about, as (north, east), or None. A field left out is 0. One in degrees is
# drawn as on a round Earth, within 0.6 % of its distance from the zero.
def at(ports):
    place = ports.get("target") or ports.get("center")
    if not place or not place.keys() & {"latitude", "longitude"}:
        return (place.get("north", 0), place.get("east", 0)) if place else None
    if not zero:
        return None
    north, east = (place.get(name, 0) - zero.get(name, 0) for name in ("latitude", "longitude"))
    return north * 111195, east * 111195 * math.cos(math.radians(zero.get("latitude", 0)))


# What the mission asked for: each node's target point, or its area.
for node in nodes:
    ports = node["ports"]
    point = at(ports)
    if point:
        chart.plot(point[1], point[0], marker="+", color=MUTED, markersize=9, linestyle="none")
        area = "radius" in ports and "center" in ports
        if area:
            chart.add_patch(plt.Circle((point[1], point[0]), ports["radius"], fill=False,
                                       edgecolor=MUTED, linestyle=(0, (4, 3)), linewidth=1))
        # The legend has the whole name.
        label = node["type"].removeprefix("Global").removeprefix("Local")
        chart.annotate(label, (point[1], point[0] + (ports["radius"] if area else 0)),
                       xytext=(0, 6) if area else (-8, -3), textcoords="offset points",
                       ha="center" if area else "right", color=MUTED, zorder=20,
                       bbox={"facecolor": "white", "edgecolor": "none", "alpha": 0.8, "pad": 1})

# Where the payload was on, if the track says: a band behind the lines.
on = [row.get("payload.active") == "1" for row in rows]
if any(on):
    chart.plot([x if lit else math.nan for x, lit in zip(east, on)], north, label="payload on",
               **PAYLOAD | {"linewidth": 12})
for axes in timelines:
    axes.fill_between(time, 0, 1, where=on, transform=axes.get_xaxis_transform(), **PAYLOAD)

# One line per stretch of one behavior, an earlier stretch drawn over a later one. Each starts on
# the last point of the one before.
start = 0
for end in range(1, len(rows) + 1):
    if end == len(rows) or rows[end]["node"] != rows[start]["node"]:
        name = rows[start]["behavior"]
        node = int(rows[start]["node"])
        ports = nodes[node]["ports"] if node < len(nodes) else {}
        style = {"color": COLORS[behaviors.index(name) % len(COLORS)], "linewidth": 2,
                 "solid_capstyle": "round", "zorder": 10 - start / len(rows)}
        span = slice(max(start - 1, 0), end)
        chart.plot(east[span], north[span], label=name, **style)
        if depth:
            timelines[1].plot(time[span], depth[span], **style)
        point = at(ports)
        if point:
            away = [math.hypot(north[row] - point[0], east[row] - point[1])
                    for row in range(start, end)]
            ranges.plot(time[start:end], away, **style)
            if "radius" in ports:
                ranges.plot([time[start], time[end - 1]], [ports["radius"]] * 2, color=MUTED,
                            linestyle=(0, (4, 3)), linewidth=1)
        start = end
for label, index, marker, side in (("start", 0, "o", "left"), ("end", -1, "s", "right")):
    chart.plot(east[index], north[index], marker=marker, color=INK, markersize=7, zorder=20,
               markeredgecolor="white", markeredgewidth=2, linestyle="none")
    chart.annotate(label, (east[index], north[index]), xytext=(8 if side == "left" else -8, -4),
                   textcoords="offset points", ha=side, zorder=20,
                   bbox={"facecolor": "white", "edgecolor": "none", "alpha": 0.8, "pad": 1})

chart.set_aspect("equal", adjustable="datalim")
chart.set(xlabel="East (m)", ylabel="North (m)")
chart.set_title(f"Mission \"{mission['tree']}\": {time[-1]:.0f} s in the simulator",
                loc="left", fontweight="bold")
handles, labels = chart.get_legend_handles_labels()
unique = dict(zip(labels, handles))
chart.legend(unique.values(), unique.keys(), frameon=False, loc="best")
if platform_path:  # the ocean current, as an arrow in the corner
    with open(platform_path[0]) as file:
        current = yaml.safe_load(file).get("sim", {}).get("current", [0, 0])
    speed = math.hypot(*current)
    if speed > 0:
        chart.annotate("", xy=(0.06 + 0.05 * current[1] / speed, 0.9 + 0.05 * current[0] / speed),
                       xytext=(0.06 - 0.05 * current[1] / speed, 0.9 - 0.05 * current[0] / speed),
                       xycoords="axes fraction", arrowprops={"arrowstyle": "->", "color": MUTED})
        chart.annotate(f"current {speed:.2f} m/s", (0.13, 0.9), xycoords="axes fraction",
                       va="center", color=MUTED)
ranges.set(ylabel="From the behavior's\ntarget or center (m)", ylim=(0, 30))
if depth:
    ranges.sharex(timelines[1])
    ranges.tick_params(labelbottom=False)
    timelines[1].invert_yaxis()
    timelines[1].set(ylabel="Depth (m)")
timelines[-1].set(xlabel="Time (s)")
for axes in (chart, *timelines):
    axes.grid(color=GRID, linewidth=0.8)
    axes.set_axisbelow(True)
    axes.spines[["top", "right"]].set_visible(False)
fig.savefig(picture_path, dpi=160)
print(f"track picture in {picture_path}")
