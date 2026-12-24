"""Measures what HoloOcean can do on this machine, for issue #169. Without Poseidon in the world:
three Cores fly their built-in simulator beside it, only as the load they will be. The demo is four
vehicles: two scouts and a target on the surface, and a torpedo. Eight show the room above that.

    python measure.py --quick     every case in miniature, about 3 minutes: do the calls work?
    python measure.py             all of it, about 15 minutes

Run it from the repository root with HoloOcean's Python and HOLODECKPATH set. Every case is a
process of its own with a time limit, and its results are on disk as soon as they are known, so
one that fails costs only itself. `out/report.md` is the comment for the issue."""
import argparse
import importlib.metadata
import inspect
import json
import math
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import time
import traceback

TICKS = 30  # per second of the world, as in bridge.py
SOUND = 1500.0  # m/s, what a delay is compared with
DEEP = 10.0  # metres, where the torpedo runs
CORES = 3  # the target has none
LIMIT = 600  # seconds, the longest a case may take
WINDOWS = sys.platform == "win32"

LOADS = ["load-4-window", "load-4-headless", "load-8-window"]
CASES = [*LOADS, "torpedo", "vessel", "beacons", "currents"]
QUICK = ["load-4-window", "torpedo", "vessel", "beacons"]


# ---- One case, in a process of its own -----------------------------------------------------------


def agent(name, kind, location, sensors=()):
    return {"agent_name": name, "agent_type": kind, "control_scheme": 0, "location": location,
            "rotation": [0, 0, 0], "sensors": [{"sensor_type": "DynamicsSensor"}, *sensors]}


def open_world(agents, window=False):
    import holoocean

    return holoocean.make(show_viewport=window, scenario_cfg={
        "name": "measure", "package_name": "Ocean", "world": "OpenWater",
        "main_agent": agents[0]["agent_name"], "ticks_per_sec": TICKS,
        "frames_per_sec": False,  # as fast as it can
        "agents": agents})


class Body:
    """One vehicle's DynamicsSensor, by name. HoloOcean's frame: z up, degrees."""

    def __init__(self, full, name):
        # With a single vehicle HoloOcean returns its sensors without its name.
        values = [float(each) for each in full.get(name, full)["DynamicsSensor"]]
        self.vx, self.vy, self.vz, self.x, self.y, self.z = values[3:9]
        self.turn_rate = math.degrees(values[14])
        self.roll, self.pitch, self.yaw = values[15:18]
        self.speed = math.hypot(self.vx, self.vy)
        if not all(map(math.isfinite, values)):
            raise ValueError(f"{name} has a state that is not a number")


def mean(values):
    return round(statistics.fmean(values), 3)


def clamp(value, most):
    return max(-most, min(most, value))


def turned(after, before):
    return math.remainder(after - before, 360)


def measure_load(save, quick, count, window):
    """How fast the world ticks with `count` vehicles: one torpedo, the rest on the surface."""
    agents = [agent("uuv", "TorpedoAUV", [0, 0, -DEEP])]
    agents += [agent(f"usv{i}", "SurfaceVessel", [0, 20 * i, 0]) for i in range(1, count)]
    with open_world(agents, window) as env:
        env.tick()
        for each in agents:  # under way, so that the physics has work to do
            env.act(each["agent_name"], [0, 0, 0, 0, 30] if each["agent_name"] == "uuv"
                    else [200, 200])
        until = time.perf_counter() + (2 if quick else 5)
        while time.perf_counter() < until:  # shaders and textures are still loading
            env.tick()
        took = []
        start = before = time.perf_counter()
        while before - start < (3 if quick else 15):
            env.tick()
            now = time.perf_counter()
            took.append(now - before)
            before = now
        save("ticks_per_second", round(len(took) / (before - start), 1))
        save("slow_ticks_percent", round(100 * sum(t > 1 / TICKS for t in took) / len(took), 1))
        save("slowest_tick_ms", round(1000 * max(took), 1))
        save("gpu", gpu("utilization.gpu,memory.used,power.draw,pstate"))


class Pilot:
    """Flies one vehicle through trials that all start from the same place."""

    def __init__(self, env, name):
        self.env, self.name = env, name
        self.body = Body(env.tick(), name)

    def place(self, z):
        self.env.agents[self.name].set_physics_state([0, 0, z], [0, 0, 0], [0, 0, 0], [0, 0, 0])
        self.fly(0.2, lambda body, last: self.idle())

    def idle(self):
        return [0.0] * (5 if self.name == "uuv" else 2)

    def fly(self, seconds, steer):
        """Every state for `seconds` of the world, commanded by steer(state, the one before)."""
        states, last = [], self.body
        for _ in range(max(1, round(seconds * TICKS))):
            self.env.act(self.name, [float(each) for each in steer(self.body, last)])
            last, self.body = self.body, Body(self.env.tick(), self.name)
            states.append(self.body)
        return states


def summary(states):
    """The second half of a run, and the quarter before the last to see if it has settled."""
    quarter = len(states) // 4
    late, earlier = states[-quarter:], states[-2 * quarter:-quarter]
    return {"speed": mean(s.speed for s in late), "speed_before": mean(s.speed for s in earlier),
            "turn_rate": mean(s.turn_rate for s in late), "climb": mean(s.vz for s in late),
            "z": mean(s.z for s in late), "pitch": mean(s.pitch for s in late)}


def glide(pilot, seconds):
    """No thrust: where it is and how fast."""
    return samples(pilot.fly(seconds, lambda body, last: pilot.idle()))


def samples(states):
    """The state at every second."""
    return [{"after": (i + 1) // TICKS, "z": round(s.z, 2), "speed": round(s.speed, 2),
             "pitch": round(s.pitch, 1), "roll": round(s.roll, 1), "yaw": round(s.yaw, 1),
             "vx": round(s.vx, 2), "vy": round(s.vy, 2)}
            for i, s in enumerate(states) if (i + 1) % TICKS == 0]


def attempt(save, key, trial):
    """One trial of a case. One that fails is noted, and the next still runs."""
    try:
        value = trial()
    except Exception:  # noqa: BLE001, whatever it is, the other trials are still worth having
        value = {"failed": traceback.format_exc()}
    save(key, value)
    return value


def fins_of(pilot, quick):
    """What each fin does, found by trying: the documentation gives no signs."""
    def nudge(fin):
        pilot.place(-DEEP)
        pilot.fly(3, lambda body, last: [0, 0, 0, 0, 50])
        before = pilot.body
        states = pilot.fly(1.5, lambda body, last:
                           [15 if i == fin else 0 for i in range(4)] + [50])
        lift = sum(s.pitch * s.vz for s in states)
        return pilot.body.pitch - before.pitch, turned(pilot.body.yaw, before.yaw), lift

    still = nudge(None)
    moved = [nudge(fin) for fin in range(4)]

    def mix(axis):
        effect = [each[axis] - still[axis] for each in moved]
        most = max(map(abs, effect))
        if most < 0.5:
            raise ValueError(f"no fin moves the vehicle: pitch, yaw, lift {[still, *moved]}")
        return [math.copysign(1, each) if abs(each) > most / 3 else 0 for each in effect]

    # Whether a positive pitch reads as nose up: does it climb when its pitch is positive?
    up = math.copysign(1, sum(each[2] for each in moved))
    return {"pitch": mix(0), "yaw": mix(1), "up": up,
            "effect_degrees": [[round(a, 2) for a in each[:2]] for each in [still, *moved]]}


def measure_torpedo(save, quick):
    with open_world([agent("uuv", "TorpedoAUV", [0, 0, -DEEP])]) as env:
        save("client", client_source(env.agents["uuv"]))
        pilot = Pilot(env, "uuv")

        def at_rest():
            pilot.place(-DEEP)
            return glide(pilot, 10 if quick else 60)

        attempt(save, "no_thrust_from_rest", at_rest)
        fins = attempt(save, "fins", lambda: fins_of(pilot, quick))

        def steer(thrust, rudder=None):
            """Holds depth, and the heading unless the rudder is given."""
            def command(body, last):
                want = clamp(4 * (-DEEP - body.z), 20)
                rate = (body.pitch - last.pitch) * TICKS * fins["up"]
                pitch = clamp(1.5 * (want - fins["up"] * body.pitch) - rate, 25) * fins["up"]
                yaw = (clamp(-1.5 * body.yaw - turned(body.yaw, last.yaw) * TICKS, 25)
                       if rudder is None else rudder)
                return [clamp(p * pitch + y * yaw, 45)
                        for p, y in zip(fins["pitch"], fins["yaw"])] + [thrust]
            return command

        # 200 shows whether 100 is the most: the documentation says percent and newtons.
        for thrust in [50] if quick else [100, 20, 10, 5, 50, 200]:
            def run(thrust=thrust):
                pilot.place(-DEEP)
                straight = summary(pilot.fly(8 if quick else 40, steer(thrust)))
                turn = summary(pilot.fly(4 if quick else 20, steer(thrust, rudder=30)))
                return {"straight": straight, "turn": turn}

            attempt(save, f"thrust {thrust}", run)

        def from_speed():
            pilot.place(-DEEP)
            pilot.fly(4 if quick else 30, steer(50))
            return glide(pilot, 10 if quick else 60)

        attempt(save, "no_thrust_from_speed", from_speed)

        # As strong as the bridge asks for. It starts at rest and points along x. With no thrust
        # the fins are centred, at 50 they hold depth and heading.
        for side, current in (("ahead", [-2.5, 0, 0]), ("abeam", [0, 2.5, 0])):
            for thrust in (0, 50):
                def drift(current=current, thrust=thrust):
                    pilot.place(-DEEP)
                    env.set_ocean_currents("uuv", current)
                    try:
                        hold = steer(thrust) if thrust else lambda body, last: pilot.idle()
                        return samples(pilot.fly(5 if quick else 20, hold))
                    finally:
                        env.set_ocean_currents("uuv", [0, 0, 0])

                attempt(save, f"current from {side}, thrust {thrust}", drift)

        def lift():
            """An upward current of 1.7 m/s: how the bridge means to float a stopped torpedo."""
            pilot.place(-DEEP)
            env.set_ocean_currents("uuv", [0, 0, 1.7])
            try:
                return glide(pilot, 5 if quick else 90)
            finally:
                env.set_ocean_currents("uuv", [0, 0, 0])

        attempt(save, "current from below, thrust 0", lift)


def measure_vessel(save, quick):
    with open_world([agent("usv", "SurfaceVessel", [0, 0, 0])]) as env:
        save("client", client_source(env.agents["usv"]))
        pilot = Pilot(env, "usv")
        pilot.fly(2 if quick else 10, lambda body, last: pilot.idle())  # finds its waterline
        waterline = pilot.body.z
        save("waterline_z", round(waterline, 2))
        # The most the thrusters give is not documented: from where it gets no faster.
        for thrust in [300] if quick else [100, 300, 1000, 1500, 3000]:
            def run(thrust=thrust):
                pilot.place(waterline)
                straight = summary(pilot.fly(8 if quick else 40, lambda b, last: [thrust] * 2))
                stop = glide(pilot, 5 if quick else 20)
                pilot.place(waterline)
                turn = summary(pilot.fly(4 if quick else 20, lambda b, last: [thrust, 0]))
                pilot.place(waterline)
                spin = summary(pilot.fly(4 if quick else 20, lambda b, last: [thrust, -thrust]))
                return {"straight": straight, "stop": stop, "turn": turn, "spin": spin}

            attempt(save, f"thrust {thrust}", run)

        def drift():
            pilot.place(waterline)
            env.set_ocean_currents("usv", [0, 2.5, 0])
            return glide(pilot, 5 if quick else 20)

        attempt(save, "current from abeam, thrust 0", drift)


def measure_beacons(save, quick):
    """usv and scout on the surface, uuv below. The scout's beacon hangs 1.5 m under its hull."""
    def beacon(number, z=0.0):
        return [{"sensor_type": "AcousticBeaconSensor", "location": [0, 0, z],
                 "configuration": {"id": number}}]

    ids = {"usv": 0, "uuv": 1, "scout": 2}
    agents = [agent("usv", "SurfaceVessel", [0, 0, 0], beacon(0)),
              agent("uuv", "TorpedoAUV", [0, 0, -DEEP], beacon(1)),
              agent("scout", "SurfaceVessel", [0, 20, 0], beacon(2, -1.5))]
    with open_world(agents) as env:
        env.tick()
        save("client", client_source(*env.beacons.values() if isinstance(env.beacons, dict)
                                     else env.beacons))

        def exchange(sends, seconds):
            """Sends at once, then everything any beacon hears: receiver, ticks later, what."""
            for source, target, kind, payload in sends:
                env.send_acoustic_message(ids[source], ids[target], kind, payload)
            heard, last = [], {}
            for tick in range(1, round(seconds * TICKS) + 1):
                full = env.tick()
                for name in ids:
                    message = full[name].get("AcousticBeaconSensor")
                    text = None if message is None else repr(message)
                    if text is not None and text != last.get(name):
                        heard.append({"by": name, "ticks": tick, "message": text})
                    last[name] = text
            return {"heard": heard, "status": [str(each) for each in env.beacons_status]}

        def far(distance):
            env.agents["uuv"].set_physics_state([distance, 0, -DEEP], *[[0, 0, 0]] * 3)
            now = env.tick()
            usv, uuv = Body(now, "usv"), Body(now, "uuv")
            return math.dist((usv.x, usv.y, usv.z), (uuv.x, uuv.y, uuv.z))

        def there_and_back(distance):
            metres = far(distance)
            wait = 1 + 2 * metres / SOUND
            return {"metres": round(metres, 1), "sound_ticks": round(metres / SOUND * TICKS, 1),
                    "usv_to_uuv": exchange([("usv", "uuv", "MSG_REQX", "down")], wait),
                    "uuv_to_usv": exchange([("uuv", "usv", "MSG_RESPX", "up")], wait),
                    "uuv_to_scout": exchange([("uuv", "scout", "MSG_RESPX", "up")], wait)}

        for distance in [150] if quick else [30, 150, 450, 900]:
            attempt(save, f"{distance} m", lambda d=distance: there_and_back(d))

        def one_way():
            far(150)
            return exchange([("usv", "uuv", "OWAY", "x" * 1000)], 2)

        def busy():
            far(450)
            return exchange([("usv", "uuv", "OWAY", "first"), ("usv", "uuv", "OWAY", "second")], 3)

        def two_at_once():
            far(450)
            return exchange([("usv", "uuv", "OWAY", "a"), ("scout", "uuv", "OWAY", "b")], 3)

        def crossing():
            far(450)
            return exchange([("usv", "uuv", "OWAY", "a"), ("uuv", "usv", "OWAY", "b")], 3)

        attempt(save, "1000 bytes, one way", one_way)
        attempt(save, "a second message while the first travels", busy)
        # Last: what these leave behind may block the beacons.
        attempt(save, "each to the other at once", crossing)
        attempt(save, "two to one at once", two_at_once)
        attempt(save, "one more after that", lambda: exchange([("usv", "uuv", "OWAY", "c")], 2))


def measure_currents(save, quick):
    """How hard a current pushes each vehicle, up to what would make it drift as real water does.
    Every run starts at rest, with no thrust but where it says so."""
    with open_world([agent("uuv", "TorpedoAUV", [0, 0, -DEEP]),
                     agent("usv", "SurfaceVessel", [0, 50, 0])]) as env:
        pilots = {"uuv": Pilot(env, "uuv"), "usv": Pilot(env, "usv")}

        def push(name, current, thrust=0):
            pilot = pilots[name]
            pilot.place(-DEEP if name == "uuv" else -0.05)  # the vessel's measured waterline
            env.set_ocean_currents(name, current)
            action = [0, 0, 0, 0, thrust] if name == "uuv" else [thrust] * 2
            try:
                return samples(pilot.fly(3 if quick else 15, lambda body, last: action))
            finally:
                env.set_ocean_currents(name, [0, 0, 0])

        for speed in [5] if quick else [2.5, 5, 7.5, 10, 15]:
            for name, side, current in (("uuv", "ahead", [-speed, 0, 0]),
                                        ("uuv", "abeam", [0, speed, 0]),
                                        ("uuv", "below", [0, 0, speed]),
                                        ("usv", "ahead", [-speed, 0, 0]),
                                        ("usv", "abeam", [0, speed, 0])):
                attempt(save, f"{name}, {speed} m/s from {side}",
                        lambda n=name, c=current: push(n, c))
        # Under way with the fins centred: does it turn or pitch?
        for speed in [5] if quick else [5, 10]:
            attempt(save, f"uuv, {speed} m/s from abeam, thrust 50",
                    lambda c=speed: push("uuv", [0, c, 0], 50))


def client_source(*parts):
    """HoloOcean's own Python for these classes: its limits and constants, for the autopilots."""
    return {kind.__name__: inspect.getsource(kind) for kind in {type(part) for part in parts}}


def run_case(name, quick, path):
    results = {}

    def save(key, value):
        results[key] = value
        path.write_text(json.dumps(results, indent=1), encoding="utf-8")

    try:
        if name.startswith("load-"):
            _, count, view = name.split("-")
            measure_load(save, quick, int(count), view == "window")
        else:
            {"torpedo": measure_torpedo, "vessel": measure_vessel,
             "beacons": measure_beacons, "currents": measure_currents}[name](save, quick)
    except Exception:
        save("failed", traceback.format_exc())
        raise


# ---- All of them ---------------------------------------------------------------------------------


def output(*command, seconds=60):
    """What a command prints, or None if it cannot run or fails."""
    try:
        return subprocess.run(command, capture_output=True, text=True, check=True,
                              timeout=seconds).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return None


def gpu(what):
    return output("nvidia-smi", f"--query-gpu={what}", "--format=csv,noheader")


def simulators():
    """The process IDs of every Holodeck that runs now. None if they cannot be listed."""
    if WINDOWS:
        text = output("tasklist", "/FI", "IMAGENAME eq Holodeck.exe", "/FO", "CSV", "/NH")
        return None if text is None else {line.split('","')[1] for line in text.splitlines()
                                          if line.lower().startswith('"holodeck.exe"')}
    return set((output("pgrep", "-x", "Holodeck") or "").split())


def run_apart(name, quick, out):
    """Runs a case as a process, and ends the simulator it started if that outlives it."""
    path = out / f"{name}.json"
    path.unlink(missing_ok=True)
    before = simulators()
    command = [sys.executable, __file__, "--case", name, "--out", str(out)]
    start = time.monotonic()
    with open(out / f"{name}.log", "w", encoding="utf-8") as log:
        process = subprocess.Popen(command + ["--quick"] * quick, stdout=log, stderr=log)
        try:
            code = process.wait(LIMIT)
        except subprocess.TimeoutExpired:
            code = f"none after {LIMIT} s"
            if WINDOWS:  # with its children: Python in a venv is itself one
                output("taskkill", "/PID", str(process.pid), "/T", "/F")
            process.kill()
            process.wait()
    after = simulators()
    # None ran before the first case, so one that is new here is this case's.
    for pid in (after - before if None not in (before, after) else ()):
        output("taskkill", "/PID", pid, "/F") if WINDOWS else output("kill", pid)
    results = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
    if code != 0:
        results.setdefault("failed", f"exit code {code}, see {name}.log")
    print(f"{name}: {'FAILED' if 'failed' in results else 'ok'}, "
          f"{time.monotonic() - start:.0f} s", flush=True)
    return results


class Cores:
    """Cores in containers that each fly the demo mission in the built-in simulator."""

    def __init__(self, repository, out):
        self.names = [f"measure-core-{i}" for i in range(CORES)]
        self.config = (repository / "deploy" / "config").resolve()
        self.trees = (out / "trees").resolve()
        self.trees.mkdir(exist_ok=True)
        for file in (repository / "demo" / "mission.yaml",
                     *(repository / "demo" / "trees").glob("*.yaml")):
            shutil.copy(file, self.trees)

    def __enter__(self):
        self.remove()
        for name in self.names:
            output("docker", "run", "--detach", "--name", name, "--hostname", "poseidon-core",
                   "-e", "ZENOH_CONFIG=/etc/poseidon/core.json5",
                   "-v", f"{self.config}:/etc/poseidon:ro",
                   "-v", f"{self.trees}:/var/lib/poseidon/trees:ro",
                   "poseidon-core", "/etc/poseidon/platform.yaml")
        time.sleep(3)
        return self

    def __exit__(self, *_):
        self.remove()

    def ask(self, name, *words):
        return output("docker", "exec", "-e", "ZENOH_CONFIG=/etc/poseidon/client.json5",
                      "-e", "POSEIDON_AS=station-1", name, "poseidon", *words, seconds=20)

    def fly(self):
        """Starts the mission in each. One that still flies it only says so."""
        for name in self.names:
            self.ask(name, "take")
            self.ask(name, "start", "demo")

    def flying(self):
        """How many Cores fly the mission now."""
        return sum("demo running" in (self.ask(name, "state") or "") for name in self.names)

    def remove(self):
        output("docker", "rm", "--force", *self.names)


def report(versions, results):
    """The measured numbers as Markdown."""
    lines = ["Measured with " + ", ".join(f"{k} {v}" for k, v in versions.items()) + ".", "",
             "**Speed of the world**, as fast as it can. A Core needs 30 ticks per second.", "",
             ("| Vehicles | Window | Ticks/s | Ticks slower than 1/30 s | Slowest | "
              "Cores flying | GPU: load, memory, power, state |"),
             "| --- | --- | --- | --- | --- | --- | --- |"]
    for name in LOADS:
        if name in results:
            _, count, view = name.split("-")
            r = results[name]
            lines.append(f"| {count} | {'yes' if view == 'window' else 'no'} | "
                         f"{r.get('ticks_per_second', 'failed')} | "
                         f"{r.get('slow_ticks_percent', '-')} % | {r.get('slowest_tick_ms', '-')} ms"
                         f" | {r.get('cores_flying', '-')} | {r.get('gpu', '-')} |")
    rates = [r["ticks_per_second"] for r in results.values() if "ticks_per_second" in r]
    if rates and all(29 < rate < 31 for rate in rates):
        lines += ["", "These sit at 30: HoloOcean may still hold its rate, so they show no margin."]

    for name in ("torpedo", "vessel"):
        lines += ["", f"**{name.capitalize()}**. Speeds in m/s, turns in degrees/s", "",
                  ("| Thrust | Speed | 10 s before | Off its depth, m | Climb | Speed in a turn | "
                   "Turn | Turn on the spot |"), "| --- | --- | --- | --- | --- | --- | --- | --- |"]
        level = -DEEP if name == "torpedo" else results.get(name, {}).get("waterline_z", 0)
        for key, r in results.get(name, {}).items():
            if key.startswith("thrust ") and "straight" in r:
                s, t = r["straight"], r["turn"]
                spin = r.get("spin", {}).get("turn_rate", "-")
                lines.append(f"| {key[7:]} | {s['speed']} | {s['speed_before']} | "
                             f"{s['z'] - level:.2f} | {s['climb']} | {t['speed']} | "
                             f"{t['turn_rate']} | {spin} |")
        glides = {k: r for k, r in results.get(name, {}).items() if k.startswith("no_thrust")}
        glides |= {f"stop after {k}": r["stop"] for k, r in results.get(name, {}).items()
                   if isinstance(r, dict) and "stop" in r}
        for key, r in glides.items():
            if isinstance(r, list):
                lines += ["", f"{key.replace('_', ' ')}, as seconds: z, speed, pitch. " + "; ".join(
                    f"{s['after']}: {s['z']}, {s['speed']}, {s['pitch']}" for s in r if s["after"] % 5 == 0)]
        for key, r in results.get(name, {}).items():
            if key.startswith("current ") and isinstance(r, list):
                lines += ["", f"{key}, as seconds: speed along x, along y, heading, pitch, z. "
                          + "; ".join(f"{s['after']}: {s['vx']}, {s['vy']}, {s['yaw']}, "
                                      f"{s['pitch']}, {s['z']}" for s in r if s["after"] % 5 == 0)]

    lines += ["", "**Acoustic beacons**, in ticks of 1/30 s after the message was sent", ""]
    for key, r in results.get("beacons", {}).items():
        if key.endswith(" m") and "metres" in r:
            lines.append(f"- {r['metres']} m, sound needs {r['sound_ticks']} ticks:")
            lines += [f"  - {way.replace('_', ' ')}: {told(r[way])}"
                      for way in ("usv_to_uuv", "uuv_to_usv", "uuv_to_scout")]
        elif isinstance(r, dict) and "heard" in r:
            lines.append(f"- {key}: {told(r)}")

    lines += ["", "**Stronger currents**: the last second's vx, vy, height gained, heading, pitch, roll",
              ""]
    for key, r in results.get("currents", {}).items():
        if isinstance(r, list):
            first, last = r[0], r[-1]
            lines.append(f"- {key}: {last['vx']}, {last['vy']}, {last['z'] - first['z']:.2f} m in "
                         f"{last['after'] - first['after']} s, {last['yaw']}, {last['pitch']}, "
                         f"{last['roll']}")

    lines += ["", "**Failed**", ""]
    failures = [(f"{case}, {key}" if key != "failed" else case, value)
                for case, r in results.items() for key, each in r.items()
                for value in [each if key == "failed" else
                              each.get("failed") if isinstance(each, dict) else None] if value]
    lines += [f"- {where}: `{why.strip().splitlines()[-1]}`" for where, why in failures] or ["None."]
    return "\n".join(lines) + "\n"


def told(exchange):
    heard = "; ".join(f"{h['by']} after {h['ticks']}: `{h['message'][:90]}`"
                      for h in exchange["heard"])
    return f"{heard or 'nothing heard'}. Then {', '.join(exchange['status'])}"


def main():
    parser = argparse.ArgumentParser(description="Measures HoloOcean for issue #169.")
    parser.add_argument("--quick", action="store_true", help="every case in miniature")
    parser.add_argument("--repository", type=pathlib.Path, default=pathlib.Path())
    parser.add_argument("--out", type=pathlib.Path)
    parser.add_argument("--only", nargs="+", choices=CASES, help="these cases again")
    parser.add_argument("--case", choices=CASES, help=argparse.SUPPRESS)
    options = parser.parse_args()
    out = options.out or pathlib.Path(__file__).parent / ("out-quick" if options.quick else "out")
    if options.case:
        run_case(options.case, options.quick, out / f"{options.case}.json")
        return
    if simulators() is None or simulators():
        raise SystemExit("A Holodeck already runs, or its processes cannot be listed. "
                         "It would share the GPU: close it first.")
    out.mkdir(parents=True, exist_ok=True)
    versions = {"HoloOcean": importlib.metadata.version("holoocean"),
                "Python": platform.python_version(), "on": platform.platform(),
                "GPU and driver": gpu("name,driver_version"),
                "Core image": output("docker", "image", "inspect", "poseidon-core",
                                     "--format", "{{.Id}} of {{.Created}}")}
    cases = options.only or (QUICK if options.quick else CASES)
    results = {}
    loads = [case for case in cases if case in LOADS]
    if loads:
        with Cores(options.repository, out) as cores:
            for case in loads:
                cores.fly()
                results[case] = run_apart(case, options.quick, out)
                results[case]["cores_flying"] = cores.flying()
    for case in cases:
        if case not in LOADS:
            results[case] = run_apart(case, options.quick, out)
    (out / "results.json").write_text(json.dumps({"versions": versions, **results}, indent=1),
                                      encoding="utf-8")
    (out / "report.md").write_text(report(versions, results), encoding="utf-8")
    print(f"\n{(out / 'report.md').read_text(encoding='utf-8')}\nin {out.resolve()}")


if __name__ == "__main__":
    main()
