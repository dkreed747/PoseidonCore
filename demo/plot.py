"""Draws a track recorded by poseidon-core, or by `poseidon track` with the mission of `poseidon get`:
plot.py <flown.yaml> <track.csv> <picture.png> [<platform.yaml>]"""
import csv
import math
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import yaml

INK, MUTED, GRID = "#191919", "#666666", "#e4e4e4"
COLORS = ["#257de0", "#f47230", "#00b894", "#f2a600"]
PAYLOAD = {"color": "#8a63d2", "alpha": 0.25, "linewidth": 0}

mission_path, track_path, picture_path, *platform_path = sys.argv[1:]
with open(mission_path) as file:
    flown = list(yaml.safe_load_all(file))
with open(track_path, newline="") as file:
    rows = list(csv.DictReader(file))
if not rows:
    sys.exit(f"{track_path} has no track")
COLUMNS = ("time", "nav.position.north", "nav.position.east")
if any(name not in rows[0] for name in COLUMNS):
    sys.exit(f"{track_path} has no position: name nav.position in `poseidon track`, or for "
             "poseidon-core in the platform file, core: { track: [nav.position] }. nav.depth beside "
             "it gives the depth chart")
rows = [row for row in rows if row["nav.position.north"]]
if not rows:
    sys.exit(f"{track_path} has no position: nav.position never had a value")
time, north, east = ([float(row[name]) for row in rows] for name in COLUMNS)
depth = [float(row["nav.depth"] or "nan") for row in rows] if "nav.depth" in rows[0] else None


def named(row):
    """The type of the behavior, which a client is not told in a fallback flight."""
    return row["behavior"] or ("fallback tree" if row["tree"] == "fallback" else "")


behaviors = list(dict.fromkeys(named(row) for row in rows if named(row)))


def flat(node):
    """A node and all below it. Without the ports that are bound to a key, whose value the file does
    not say."""
    node["ports"] = {name: value for name, value in node.get("ports", {}).items()
                     if not str(value).startswith("$")}
    return [node] + [each for child in node.get("children", []) for each in flat(child)]


def ports_of(tree, path):
    """What a node has, or the use of the subtree that it is in, if the file has not its nodes."""
    while (tree, path) not in nodes and "/" in path:
        path = path.rpartition("/")[0]
    return nodes.get((tree, path), {}).get("ports", {})


def leg(row):
    """The behavior that a row is of."""
    return row["tree"], row["node"]


nodes = {(name, str(node["id"])): node for name, tree in zip(("mission", "fallback"), flown)
         for node in flat(tree["root"])}
sim = {}
if platform_path:
    with open(platform_path[0]) as file:
        sim = yaml.safe_load(file).get("sim") or {}
zero = sim.get("geo_origin")
plt.rcParams.update({"font.size": 10, "text.color": INK, "axes.labelcolor": MUTED,
                     "axes.edgecolor": GRID, "xtick.color": MUTED, "ytick.color": MUTED})
heights = [4, 1.4, 1] if depth else [4, 1.4]
fig, (chart, *timelines) = plt.subplots(
    len(heights), 1, figsize=(8, 1.875 * sum(heights)), height_ratios=heights,
    layout="constrained")
ranges = timelines[0]


def at(ports):
    place = ports.get("target") or ports.get("center")
    if not place or not place.keys() & {"latitude", "longitude"}:
        return (place.get("north", 0), place.get("east", 0)) if place else None
    if not zero:
        return None
    north, east = (place.get(name, 0) - zero.get(name, 0) for name in ("latitude", "longitude"))
    east = math.remainder(east, 360)
    return north * 111195, east * 111195 * math.cos(math.radians(zero.get("latitude", 0)))


for node in nodes.values():
    ports = node["ports"]
    point = at(ports)
    if point and not node.get("children"):
        chart.plot(point[1], point[0], marker="+", color=MUTED, markersize=9, linestyle="none")
        area = "radius" in ports and "center" in ports
        if area:
            chart.add_patch(plt.Circle((point[1], point[0]), ports["radius"], fill=False,
                                       edgecolor=MUTED, linestyle=(0, (4, 3)), linewidth=1))
        label = node["type"].partition("@")[0].removeprefix("Global").removeprefix("Local")
        chart.annotate(label, (point[1], point[0] + (ports["radius"] if area else 0)),
                       xytext=(0, 6) if area else (-8, -3), textcoords="offset points",
                       ha="center" if area else "right", color=MUTED, zorder=20,
                       bbox={"facecolor": "white", "edgecolor": "none", "alpha": 0.8, "pad": 1})

on = [row.get("payload.active") == "1" for row in rows]
if any(on):
    chart.plot([x if lit else math.nan for x, lit in zip(east, on)], north, label="payload on",
               **PAYLOAD | {"linewidth": 12})
for axes in timelines:
    axes.fill_between(time, 0, 1, where=on, transform=axes.get_xaxis_transform(), **PAYLOAD)

start = 0
for end in range(1, len(rows) + 1):
    if end == len(rows) or leg(rows[end]) != leg(rows[start]):
        name = named(rows[start])
        ports = ports_of(*leg(rows[start])) if name else {}
        color = COLORS[behaviors.index(name) % len(COLORS)] if name else MUTED
        style = {"color": color, "linewidth": 2,
                 "solid_capstyle": "round", "zorder": 10 - start / len(rows)}
        span = slice(max(start - 1, 0), end)
        chart.plot(east[span], north[span], label=name or "no behavior", **style)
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
chart.set_title(f"Mission \"{flown[0]['tree']}\": {time[-1]:.0f} s in the simulator",
                loc="left", fontweight="bold")
handles, labels = chart.get_legend_handles_labels()
unique = dict(zip(labels, handles))
chart.legend(unique.values(), unique.keys(), frameon=False, loc="best")
if platform_path:
    current = sim.get("current", [0, 0])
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
