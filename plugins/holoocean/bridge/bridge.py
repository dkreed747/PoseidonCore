"""Flies HoloOcean vehicles for Poseidon Cores, one Core to a vehicle. Runs where HoloOcean runs,
with HoloOcean's Python: bridge.py <world.json> [--headless] [--track <file.csv>]
[--fly <command>]. See plugins/holoocean/README.md."""
import argparse
import contextlib
import dataclasses
import itertools
import json
import math
import pathlib
import socket
import subprocess
import sys
import threading

from modem import LEAST_FRAME, MOST_FRAME, SENSOR, Modems
from target import LEG_SECONDS, Target
from vehicle import KINDS, Setpoints, State

WIRE_VERSION = "v4"
TICKS = 30
DEFAULT_KIND = "HoveringAUV"
LOADS = ("hotel_w", "payload_w", "propulsion_w")
BATTERY = ("battery", "battery_wh", *LOADS)
PLATFORM = (*BATTERY, "detector_range")
TARGET = "target"
TARGET_SETTINGS = ("center", "radius", "start", "speed", "seed")
MODEM = "modem"
MODEM_SETTINGS = ("frame", "rate", "range")


class Link:
    """The UDP side: setpoints in, the vehicle's state back to the Core that sent them."""

    def __init__(self, vehicles, port, host="127.0.0.1", modem=None):
        self.vehicles = vehicles
        self.modems = None if modem is None else Modems(vehicles, self.answer, **modem)
        self.cores = {}
        self.refused = set()
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind((host, port))
        self.socket.setblocking(False)

    def receive(self):
        """Takes what has arrived, up to a bound: a flood must not hold up the vehicles."""
        for _ in range(100):
            try:
                datagram, core = self.socket.recvfrom(512)
            except BlockingIOError:
                return
            except OSError:
                continue
            try:
                words = datagram.decode("ascii").split()
                if words[2:3] == [MODEM]:
                    self.receive_sound(core, *words)
                    continue
                wire, name, yaw, speed, depth, payload = words
                if wire != WIRE_VERSION:
                    raise ValueError(wire)
                dives = depth != "-"
                setpoints = Setpoints(float(yaw), float(speed), float(depth) if dives else 0.0,
                                      payload == "1")
            except (TypeError, ValueError):
                self.refuse(core, "not a command. Are the bridge and the Core's adapter of one version?")
                continue
            vehicle = self.vehicles.get(name)
            if vehicle is None:
                self.refuse(core, self.unknown(name))
            elif dives and not vehicle.DIVES:
                self.refuse(core, f"{name} is a {type(vehicle).__name__}, which has no depth. Its "
                                  "Core needs 'core: { plugins: surface }' in its platform file "
                                  "and the adapter's surface build in deploy/surface/")
            elif vehicle.DIVES and not dives:
                self.refuse(core, f"{name} is a {type(vehicle).__name__}, which dives. Its Core's "
                                  "platform file must not say 'plugins: surface'")
            elif self.cores.get(name) == core or vehicle.silent:
                if self.cores.get(name) != core:
                    print(f"{name} follows the Core at {core}", flush=True)
                    self.cores[name] = core
                vehicle.command(setpoints)
            else:
                self.refuse(core, f"{name} follows another Core, at {self.cores[name]}")

    def receive_sound(self, core, wire, name, _, turn="0", frame=""):
        if wire != WIRE_VERSION:
            raise ValueError(wire)
        turn, frame = int(turn), bytes.fromhex(frame)
        if self.modems is None:
            why = f"it links {name} by sound, and this world file has no '{MODEM}'"
        elif name not in self.vehicles:
            why = self.unknown(name)
        elif frame:
            why = self.modems.speak(name, core, turn, frame)
        else:
            why = self.modems.greet(name, core)
        if why:
            self.refuse(core, why)

    def unknown(self, name):
        return f"no vehicle {name!r} here, only {', '.join(self.vehicles)}"

    def answer(self, text, core):
        with contextlib.suppress(OSError):
            self.socket.sendto(f"{WIRE_VERSION} {text}".encode("ascii"), core)

    def refuse(self, core, why):
        """Says so once for each sender and reason, and no more at all after a hundred."""
        if len(self.refused) < 100 and (core, why) not in self.refused:
            self.refused.add((core, why))
            print(f"refused {core}: {why}", flush=True)

    def send(self, name, state, target=None):
        vehicle = self.vehicles[name]
        if vehicle.silent:
            return
        contact = "0 0 0 0 0"
        if target and vehicle.sees(state, target):
            course = math.atan2(target.v_east, target.v_north) % math.tau
            contact = (f"1 {target.north:.3f} {target.east:.3f} {course:.6f} "
                       f"{math.hypot(target.v_north, target.v_east):.3f}")
        text = (f"{state.north:.3f} {state.east:.3f} {state.depth:.3f} "
                f"{state.yaw:.6f} "
                f"{math.hypot(state.v_north, state.v_east):.3f} {vehicle.engaged:d} "
                f"{vehicle.battery:.6f} {vehicle.payload:d} {vehicle.connected:d} "
                f"{vehicle.MIN_SPEED} {vehicle.MAX_SPEED} {vehicle.YAW_RATE} "
                f"{vehicle.current[0]} {vehicle.current[1]} {contact}")
        self.answer(text, self.cores[name])


def check(world):
    """Stops on the first thing in a world file that cannot be flown, and names it."""

    def need(fits, what):
        if not fits:
            raise SystemExit(f"world file: {what}")

    def numbers(value, count):
        return (isinstance(value, list) and len(value) == count
                and all(type(each) in (int, float) and math.isfinite(each) for each in value))

    needed = {"world", "port", "origin", "vehicles"}
    need(isinstance(world, dict) and needed <= world.keys() <= needed | {"current", TARGET, MODEM},
         "needs 'world', 'port', 'origin' and 'vehicles', and may have 'current', 'target' and "
         "'modem', only these")
    current = world.get("current", [0, 0])
    need(numbers(current, 2), "'current' must be [north, east]")
    need(isinstance(world["world"], str), "'world' must be a name")
    need(type(world["port"]) is int and 0 < world["port"] < 65536, "'port' must be 1 to 65535")
    need(numbers(world["origin"], 2), "'origin' must be [x, y]")
    need(isinstance(world["vehicles"], dict) and world["vehicles"], "'vehicles' has no vehicle")
    for name, settings in world["vehicles"].items():
        need(name.isascii() and name.split() == [name], f"{name!r} must be one ASCII word")
        need(isinstance(settings, dict) and numbers(settings.get("start"), 3),
             f"{name} needs 'start': [north, east, depth]")
        need(settings.get("kind", DEFAULT_KIND) in (*KINDS,),
             f"{name}: 'kind' must be {' or '.join(KINDS)}")
        kind = KINDS[settings.get("kind", DEFAULT_KIND)]
        need(math.hypot(*current) <= kind.MAX_CURRENT,
             f"{name}: a {kind.__name__} takes a 'current' of at most {kind.MAX_CURRENT} m/s")
        need(kind.DIVES or settings["start"][2] == 0,
             f"{name}: a {kind.__name__} starts at depth 0")
        for key, value in settings.items():
            need(key in ("start", "kind", "yaw", *PLATFORM), f"{name} has an unknown '{key}'")
            need(key in ("start", "kind") or numbers([value], 1),
                 f"{name}: '{key}' must be a number")
        need(abs(settings.get("yaw", 0)) <= math.tau,
             f"{name}: 'yaw' must be in radians, from -2 pi to 2 pi")
        need(0 <= settings.get("battery", 1) <= 1, f"{name}: 'battery' must be 0 to 1")
        need(settings.get("battery_wh", 1) > 0, f"{name}: 'battery_wh' must be more than 0")
        for load in LOADS:
            need(settings.get(load, 0) >= 0, f"{name}: '{load}' must not be negative")
        need(settings.get("detector_range", 1) > 0, f"{name}: 'detector_range' must be more than 0")
    if MODEM in world:
        modem = world[MODEM]
        need(isinstance(modem, dict) and modem.keys() <= {*MODEM_SETTINGS},
             "'modem' may have 'frame', 'rate' and 'range', only these")
        need(len(world["vehicles"]) > 1, "a 'modem' needs a second vehicle to talk to")
        need(numbers([*modem.values()], len(modem)), "modem: every setting must be a number")
        frame = modem.get("frame", LEAST_FRAME)
        need(type(frame) is int and LEAST_FRAME <= frame <= MOST_FRAME,
             f"modem: 'frame' must be a whole number of bytes, {LEAST_FRAME} to {MOST_FRAME}")
        need(modem.get("rate", 1) >= 1, "modem: 'rate' must be at least 1 bit/s")
        need(modem.get("range", 1) > 0, "modem: 'range' must be more than 0")
    detects = any("detector_range" in settings for settings in world["vehicles"].values())
    need(TARGET in world or not detects, "a 'detector_range' needs a 'target' to detect")
    if TARGET not in world:
        return
    target = world[TARGET]
    need(isinstance(target, dict) and {"center", "radius"} <= target.keys() <= {*TARGET_SETTINGS},
         "'target' needs 'center' and 'radius', and may have 'start', 'speed' and 'seed', "
         "only these")
    need(detects, "'target' needs a vehicle with a 'detector_range' to see it")
    need(TARGET not in world["vehicles"], "with a 'target', no vehicle can have that name")
    need(numbers(target["center"], 2), "target: 'center' must be [north, east]")
    need(numbers(target.get("start", [0, 0]), 2), "target: 'start' must be [north, east]")
    need(numbers([target["radius"], target.get("speed", 0)], 2),
         "target: 'radius' and 'speed' must be numbers")
    need(type(target.get("seed", 1)) is int, "target: 'seed' must be a whole number")
    whole = Target(**target)
    need(0 <= whole.speed <= Target.MAX_SPEED,
         f"target: 'speed' must be 0 to {Target.MAX_SPEED} m/s")
    need(whole.radius > 0 and whole.radius >= whole.speed * LEG_SECONDS,
         f"target: 'radius' must be more than 0, and {LEG_SECONDS} s at its 'speed' to turn in")
    need(math.dist(whole.start, whole.center) <= whole.radius,
         "target: 'start' must be within 'radius' of 'center'")


def state_of(dynamics, origin):
    """HoloOcean's DynamicsSensor in Poseidon's frame. HoloOcean's is north-west-up, and its yaw is
    in degrees, counterclockwise."""
    vx, vy, vz, x, y, z = (float(each) for each in dynamics[3:9])
    return State(north=x - origin[0], east=origin[1] - y, depth=-z,
                 yaw=-math.radians(float(dynamics[17])) % math.tau,
                 v_north=vx, v_east=-vy, v_down=-vz,
                 yaw_rate=-float(dynamics[14]),
                 pitch=-math.radians(float(dynamics[16])))


def scenario_of(world):
    """The HoloOcean scenario for a world file: an agent per vehicle, on its thrusters and fins."""
    origin = world["origin"]
    agents = dict(world["vehicles"])
    if TARGET in world:
        agents[TARGET] = {"kind": "SurfaceVessel", "start": [*Target(**world[TARGET]).start, 0]}
    beacons = {name: [{"sensor_type": SENSOR, "configuration": {"id": number}}]
               for number, name in enumerate(world["vehicles"]) if MODEM in world}
    return {
        "name": "poseidon",
        "package_name": "Ocean",
        "world": world["world"],
        "main_agent": next(iter(world["vehicles"])),
        "ticks_per_sec": TICKS,
        "frames_per_sec": TICKS,
        "agents": [
            {
                "agent_name": name,
                "agent_type": vehicle.get("kind", DEFAULT_KIND),
                "control_scheme": 0,
                "location": [origin[0] + vehicle["start"][0], origin[1] - vehicle["start"][1],
                             -vehicle["start"][2]],
                "rotation": [0, 0, -math.degrees(vehicle.get("yaw", 0))],
                "sensors": [{"sensor_type": "DynamicsSensor"}, *beacons.get(name, [])],
            }
            for name, vehicle in agents.items()
        ],
    }


def listen(vehicles, lines):
    """The platform stop, typed where the bridge runs: `stop` for every vehicle, or `stop <vehicle>`."""
    for line in lines:
        word, *names = line.lower().split() or [""]
        if word == "stop" and {*names} <= {name.lower() for name in vehicles}:
            for name, vehicle in vehicles.items():
                if not names or name.lower() in names:
                    vehicle.stop()
                    print(f"{name} is stopped for good, on the surface", flush=True)
        else:
            print(f"say: stop, or stop <vehicle>: {', '.join(vehicles)}", flush=True)


def run(env, world, link, track=None, over=lambda: False):
    """Steps the world until the flight is `over`: one tick of every vehicle's platform, then one
    of the ocean.
    Writes where every vehicle is to `track`, a file, once a second."""
    target = {TARGET: Target(**world[TARGET])} if TARGET in world else {}
    agents = {**target, **link.vehicles}
    full = env.tick()
    for tick in itertools.count():
        if over():
            return
        link.receive()
        contact = None
        states = {}
        for name, vehicle in agents.items():
            sensors = full[name] if len(agents) > 1 else full
            state = state_of(sensors["DynamicsSensor"], world["origin"])
            if not all(map(math.isfinite, dataclasses.astuple(state))):
                env.act(name, list(vehicle.OFF))
                continue
            states[name] = state
            env.act(name, vehicle.update(state, 1 / TICKS))
            north, east, up = vehicle.felt(state)
            env.set_ocean_currents(name, [north, -east, up])
            if name in target:
                contact = state
            else:
                link.send(name, state, contact)
            if track and tick % TICKS == 0:
                print(tick // TICKS, name, f"{state.north:.2f}", f"{state.east:.2f}",
                      f"{state.depth:.2f}", sep=",", file=track, flush=True)
        if link.modems:
            link.modems.update(env, 1 / TICKS, full, states)
        full = env.tick()


def vehicles_of(world):
    """The platform of each vehicle in a world file."""
    return {name: KINDS[each.get("kind", DEFAULT_KIND)](
                world.get("current", (0, 0)), **{key: each[key] for key in PLATFORM if key in each})
            for name, each in world["vehicles"].items()}


def main():
    parser = argparse.ArgumentParser(description="Flies HoloOcean vehicles for Poseidon Cores.")
    parser.add_argument("world", help="the world file")
    parser.add_argument("--headless", action="store_true", help="open no window")
    parser.add_argument("--track", type=pathlib.Path, help="write the vehicles' tracks here, CSV")
    parser.add_argument("--fly", nargs=argparse.REMAINDER, metavar="COMMAND",
                        help="run this once the world is open, and close the world when it ends. "
                             "Takes the rest of the line")
    options = parser.parse_args()
    if options.fly == []:
        parser.error("--fly needs a command")
    with open(options.world, encoding="utf-8") as file:
        world = json.load(file)
    check(world)
    try:
        track = options.track.open("w") if options.track else None
    except OSError as error:
        raise SystemExit(f"track file: {error}") from None
    if track:
        print("time,vehicle,north,east,depth", file=track)
    import holoocean

    link = Link(vehicles_of(world), world["port"], modem=world.get(MODEM))
    with holoocean.make(scenario_cfg=scenario_of(world),
                        show_viewport=not options.headless) as env:
        print(f"{', '.join(link.vehicles)} in {world['world']}, port {world['port']}. Type `stop` "
              "here to stop them all for good, or `stop <vehicle>`", flush=True)
        if link.modems:
            print(f"modem: each vehicle speaks every {link.modems.turn_s:.1f} s", flush=True)
        threading.Thread(target=listen, args=(link.vehicles, sys.stdin or ()), daemon=True).start()
        if options.fly:
            with subprocess.Popen(options.fly, stdin=subprocess.DEVNULL) as flight:
                run(env, world, link, track, lambda: flight.poll() is not None)
            sys.exit(flight.returncode)
        run(env, world, link, track)


if __name__ == "__main__":
    main()
