import contextlib
import functools
import io
import itertools
import json
import math
import pathlib
import socket
import subprocess
import sys
import time
import unittest
import unittest.mock

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "bridge"))
import bridge
from target import Target
from vehicle import HoveringAUV, State, SurfaceVessel, TorpedoAUV

STEP = 1 / bridge.TICKS
EAST = math.pi / 2


class Done(Exception):
    """The flight's time is up."""

class FakeOcean:
    """Stands in for HoloOcean: its interface and frames, and how its vehicles move as measured in
    HoloOcean 2.4.1, without its engine. What the TorpedoAUV was not measured for is taken from
    what was: it pitches as it turns, rights itself as an upward current let it, and between rest
    and 1.6 m/s a current turns it in proportion.

    https://github.com/dkreed747/poseidoncore/issues/169
    https://github.com/dkreed747/poseidoncore/issues/670"""

    MASS, INERTIA, YAW_DAMPING = 31.0, 2.5, 0.75
    TORPEDO_MASS, TORPEDO_DAMPING, TORPEDO_DRAG = 36.0, 31.0, 0.14
    VESSEL_MASS = VESSEL_DAMPING = 667.0
    VESSEL_DRAG = 2.2
    VESSEL_YAW_RATE_PER_NEWTON = 0.00021

    def __init__(self, scenario, seconds=math.inf):
        self.bodies = {agent["agent_name"]: [*agent["location"],
                                             math.radians(agent["rotation"][2]), 0, 0, 0, 0, 0, 0]
                       for agent in scenario["agents"]}
        self.kinds = {agent["agent_name"]: agent["agent_type"] for agent in scenario["agents"]}
        self.currents = {}
        self.actions = {}
        self.beacons = [agent["agent_name"] for agent in scenario["agents"]
                        if any(each["sensor_type"] == "AcousticBeaconSensor"
                               for each in agent["sensors"])]
        self.sound = {}
        self.time = 0.0
        self.left = seconds * bridge.TICKS
        self.each_tick = lambda: None

    def set_ocean_currents(self, name, velocity):
        self.currents[name] = velocity

    def act(self, name, action):
        if self.kinds[name] == "TorpedoAUV":
            assert len(action) == 5 and all(abs(fin) <= 30.001 for fin in action[:4])
            assert abs(action[4]) <= TorpedoAUV.MAX_THRUST
        elif self.kinds[name] == "SurfaceVessel":
            assert len(action) == 2 and all(abs(each) <= SurfaceVessel.MAX_THRUST
                                            for each in action)
        else:
            assert len(action) == 8 and all(abs(each) <= HoveringAUV.MAX_THRUST for each in action)
        self.actions[name] = action

    def send_acoustic_message(self, source, to, kind, data):
        if source in self.sound:
            return
        way = math.dist(*(self.bodies[self.beacons[each]][:3] for each in (source, to)))
        self.sound[source] = [math.ceil(way / 1500 * bridge.TICKS) + 1, self.beacons[to],
                              [kind, source, data]]
        if len(self.sound) > 1:
            self.sound.clear()

    def listen(self, sensors):
        for source, sound in [*self.sound.items()]:
            sound[0] -= 1
            if sound[0] == 0:
                _, to, sensors[to]["AcousticBeaconSensor"] = self.sound.pop(source)

    def tick(self):
        self.left -= 1
        if self.left < 0:
            raise Done
        self.time += STEP
        self.each_tick()
        moves = {"HoveringAUV": self.hover, "TorpedoAUV": self.swim, "SurfaceVessel": self.sail}
        for name, force in self.actions.items():
            moves[self.kinds[name]](self.bodies[name], force, self.currents.get(name, [0, 0, 0]))
        sensors = {}
        for name, (x, y, z, yaw, vx, vy, vz, rate, pitch, _) in self.bodies.items():
            sensors[name] = {"DynamicsSensor":
                             [0, 0, 0, vx, vy, vz, x, y, z, 0, 0, 0, 0, 0, rate, 0,
                              -math.degrees(pitch),
                              math.degrees(math.remainder(yaw, math.tau))]}
        self.listen(sensors)
        return sensors if len(sensors) > 1 else next(iter(sensors.values()))

    def hover(self, body, force, current):
        forward = left = torque = 0
        for (along, across, side), push in zip(
                ((0.13, -0.18, 1), (0.13, 0.18, -1), (-0.15, 0.18, 1), (-0.15, -0.18, -1)),
                force[4:]):
            forward += push / math.sqrt(2)
            left += side * push / math.sqrt(2)
            torque += (along * side - across) * push / math.sqrt(2)
        self.push(body, (forward, left, sum(force[:4])), torque / self.INERTIA, current,
                  self.MASS, self.MASS, 2.0)

    def sail(self, body, force, current):
        left, right = force
        settled_yaw_rate = (right - left) * self.VESSEL_YAW_RATE_PER_NEWTON
        self.push(body, (left + right, 0, 0), self.YAW_DAMPING * settled_yaw_rate, current,
                  self.VESSEL_MASS, self.VESSEL_DAMPING, self.VESSEL_DRAG)

    def push(self, body, force, yaw_push, current, mass, damping, drag):
        yaw = body[3]
        forward, left, up = force
        thrust = (forward * math.cos(yaw) - left * math.sin(yaw),
                  forward * math.sin(yaw) + left * math.cos(yaw),
                  up)
        water = [current[axis] - body[4 + axis] for axis in range(3)]
        for axis in range(3):
            hold = drag * math.hypot(*water) * water[axis] - damping * body[4 + axis]
            body[4 + axis] += (thrust[axis] + hold) / mass * STEP
        body[7] += (yaw_push - self.YAW_DAMPING * body[7]) * STEP
        for axis in range(4):
            body[axis] += body[4 + axis] * STEP

    def swim(self, body, action, current):
        lowers, clockwise, lifts, counterclockwise, thrust = action
        yaw, pitch = body[3], body[8]
        nose = (math.cos(pitch) * math.cos(yaw), math.cos(pitch) * math.sin(yaw), math.sin(pitch))
        ahead = sum(over * along for over, along in zip(body[4:7], nose))
        water = [current[axis] - body[4 + axis] for axis in range(3)]
        flow = math.hypot(*water)
        for axis in range(3):
            push = (thrust * nose[axis] + self.TORPEDO_DRAG * flow * water[axis]
                    - self.TORPEDO_DAMPING * body[4 + axis])
            body[4 + axis] += push / self.TORPEDO_MASS * STEP
        power = 0.13 * ahead * abs(ahead)
        damping = 0.75 + 0.54 * ahead**2
        from_abeam = water[1] * math.cos(yaw) - water[0] * math.sin(yaw)
        along = water[0] * math.cos(yaw) + water[1] * math.sin(yaw)
        from_below = water[2] * math.cos(pitch) - along * math.sin(pitch)
        swing = (0.0013 * abs(ahead) - 0.0002) * flow
        body[7] += (power * math.radians(counterclockwise - clockwise) + swing * from_abeam
                    - damping * body[7]) * STEP
        body[9] += (power * math.radians(lifts - lowers) + swing * from_below
                    - 0.2 * math.sin(pitch)
                    - damping * body[9]) * STEP
        for axis in range(4):
            body[axis] += body[4 + axis] * STEP
        body[8] += body[9] * STEP


def world_of(**vehicles):
    return {"world": "OpenWater", "port": 0, "origin": [100, 50], "vehicles": vehicles}


class Flight:
    """A bridge on a fake ocean, and a Core's socket for each vehicle."""

    def __init__(self, world):
        self.world = world
        self.link = bridge.Link(bridge.vehicles_of(world), 0, modem=world.get("modem"))
        self.ocean = FakeOcean(bridge.scenario_of(world))
        for vehicle in self.link.vehicles.values():
            vehicle.clock = lambda: self.ocean.time
        self.track = None
        self.commands = {}
        self.heard = {}
        self.cores = {name: self.core() for name in world["vehicles"]}
        self.ocean.each_tick = self.speak
        self.ticks = itertools.count()

    def core(self):
        core = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        core.connect(self.link.socket.getsockname())
        core.setblocking(False)
        return core

    def speak(self):
        for name, core in self.cores.items():
            with contextlib.suppress(BlockingIOError):
                while True:
                    wire, *state = core.recv(512).split()
                    assert wire == b"v4"
                    self.heard[name] = [float(each) for each in state]
        if next(self.ticks) % 3 == 0:
            for name, command in self.commands.items():
                self.cores[name].send(f"v4 {name} {command}".encode())

    def run(self, seconds):
        self.ocean.left = seconds * bridge.TICKS
        with contextlib.suppress(Done):
            bridge.run(self.ocean, self.world, self.link, self.track)

    def telemetry(self, name="auv0"):
        return self.heard.get(name)

    def close(self):
        for each in (self.link.socket, *self.cores.values()):
            each.close()


def silence(flight):
    flight.commands.clear()


def stop(flight):
    with contextlib.redirect_stdout(io.StringIO()):
        bridge.listen(flight.link.vehicles, ["stop\n"])


def wait_for_the_flat_battery(_flight):
    pass


def nobody_commands(flight):
    flight.commands["auv0"] = "nan 0 0 0"


def nobody_commands_a_vessel(flight):
    flight.commands["auv0"] = "nan 0 - 0"


class BridgeTest(unittest.TestCase):
    def fly(self, world):
        flight = Flight(world)
        self.addCleanup(flight.close)
        return flight

    def test_reaches_the_yaw_the_speed_and_the_depth(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 1]}))
        flight.commands["auv0"] = f"{EAST} 0.8 5 1"
        flight.run(60)
        north, east, depth, yaw, speed, engaged, _, payload, connected = flight.telemetry()[:9]
        self.assertAlmostEqual(yaw, EAST, delta=0.02)
        self.assertAlmostEqual(speed, 0.8, delta=0.05)
        self.assertAlmostEqual(depth, 5, delta=0.1)
        self.assertGreater(east, 35)
        self.assertLess(abs(north), 5)
        self.assertEqual((engaged, payload, connected), (1, 1, 0))

    def test_reports_in_the_local_frame(self):
        flight = self.fly(world_of(auv0={"start": [3, 4, 5], "yaw": 3 * EAST}))
        self.assertEqual(flight.ocean.bodies["auv0"][:3], [103, 46, -5])
        flight.commands["auv0"] = "inf nan -inf 0"
        flight.run(5)
        north, east, depth, yaw = flight.telemetry()[:4]
        self.assertAlmostEqual(north, 3, delta=0.1)
        self.assertAlmostEqual(east, 4, delta=0.1)
        self.assertLess(depth, 4)
        self.assertAlmostEqual(yaw, 3 * EAST, delta=0.02)

    def test_turns_the_short_way(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 5], "yaw": -0.17}))
        flight.commands["auv0"] = "0.35 0 5 0"
        flight.run(1.5)
        yaw = flight.telemetry()[3]
        self.assertTrue(yaw > math.tau - 0.18 or yaw < 0.37, yaw)

    def test_a_stop_in_mid_turn_holds_the_yaw_the_vehicle_has(self):
        for silent in (False, True):
            with self.subTest(silent=silent):
                flight = self.fly(world_of(auv0={"start": [0, 0, 5]}))
                flight.commands["auv0"] = "3.09 0 5 0"
                flight.run(3)
                if silent:
                    flight.commands.clear()
                    flight.run(1)
                else:
                    flight.commands["auv0"] = "nan 0 0 0"
                yaw = flight.ocean.bodies["auv0"][3]
                self.assertTrue(0.5 < -yaw < 2.1, yaw)
                flight.run(10)
                held = flight.ocean.bodies["auv0"][3]
                self.assertAlmostEqual(held, yaw, delta=0.09)

    def test_a_stopped_vehicle_drifts_with_the_current(self):
        flight = self.fly({**world_of(auv0={"start": [0, 0, 5]}), "current": [0, 0.3]})
        flight.commands["auv0"] = "0 0 5 0"
        flight.run(30)
        north, east, _, _, speed = flight.telemetry()[:5]
        self.assertAlmostEqual(speed, 0.3, delta=0.01)
        self.assertGreater(east, 8)
        self.assertLess(abs(north), 0.1)

    def test_the_current_carries_a_driven_vehicle(self):
        flight = self.fly({**world_of(auv0={"start": [0, 0, 5]}), "current": [0, 0.3]})
        flight.commands["auv0"] = "0 1 5 0"
        flight.run(30)
        north, east = flight.telemetry()[:2]
        flight.run(10)
        self.assertAlmostEqual(flight.telemetry()[0] - north, 10, delta=0.3)
        self.assertAlmostEqual(flight.telemetry()[1] - east, 3, delta=0.2)

    def test_the_platform_stop_is_for_good(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}, auv1={"start": [0, 20, 3]}))
        flight.commands = {"auv0": "0 0.8 3 1", "auv1": "0 0.8 3 1"}
        flight.run(5)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            bridge.listen(flight.link.vehicles, ["halt\n", "\n", "stop auv9\n", " STOP  Auv0 \n"])
        self.assertEqual(said.getvalue().count("say: stop, or stop <vehicle>: auv0, auv1"), 3)
        flight.run(30)
        _, _, depth, _, speed, engaged, _, payload, _ = flight.telemetry()[:9]
        self.assertEqual((engaged, payload), (0, 0))
        self.assertLess(depth, 1)
        self.assertLess(speed, 0.05)
        self.assertEqual(flight.telemetry("auv1")[5], 1)
        with contextlib.redirect_stdout(said):
            bridge.listen(flight.link.vehicles, ["Stop\n"])
        flight.run(1)
        self.assertEqual(flight.telemetry("auv1")[5], 0)

    def test_refuses_a_track_it_cannot_write_before_it_starts_the_ocean(self):
        world = pathlib.Path(bridge.__file__).with_name("world.json")
        with unittest.mock.patch("sys.argv", ["bridge.py", str(world), "--track", "none/a.csv"]):
            self.assertRaisesRegex(SystemExit, "track file: .*none", bridge.main)

    def test_refuses_a_flight_without_a_command(self):
        said = io.StringIO()
        with (unittest.mock.patch("sys.argv", ["bridge.py", "world.json", "--fly"]),
              contextlib.redirect_stderr(said), self.assertRaises(SystemExit)):
            bridge.main()
        self.assertIn("--fly needs a command", said.getvalue())

    def test_outlives_a_vehicle_that_does_not_know_where_it_is(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        flight.commands["auv0"] = "0 0.8 3 0"
        known = flight.ocean.bodies["auv0"]
        flight.ocean.bodies["auv0"] = [math.nan] * 10
        flight.run(1)
        self.assertIsNone(flight.telemetry())
        flight.ocean.bodies["auv0"] = known
        flight.run(10)
        self.assertAlmostEqual(flight.telemetry()[4], 0.8, delta=0.05)
        torpedo = self.torpedo()
        torpedo.ocean.bodies["auv0"] = [math.nan] * 10
        torpedo.run(1)
        self.assertIsNone(torpedo.telemetry())

    def test_records_the_track_once_a_second(self):
        flight = self.fly(world_of(auv0={"start": [1, 2, 3]}))
        flight.track = io.StringIO()
        flight.run(3.5)
        lines = flight.track.getvalue().splitlines()
        self.assertEqual([line.split(",")[:2] for line in lines],
                         [[str(second), "auv0"] for second in range(4)])
        self.assertEqual(lines[0], "0,auv0,1.00,2.00,3.00")

    def test_surfaces_and_stops_when_the_core_goes_silent(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 5]}))
        flight.commands["auv0"] = "0 0.8 5 1"
        flight.run(20)
        flight.commands.clear()
        flight.run(2)
        flight.heard.clear()
        flight.run(38)
        self.assertIsNone(flight.telemetry())
        flight.commands["auv0"] = "nan 0 0 0"
        flight.run(0.5)
        _, _, depth, _, speed, engaged, _, payload, connected = flight.telemetry()[:9]
        self.assertLess(depth, 1)
        self.assertLess(speed, 0.05)
        self.assertEqual((engaged, payload, connected), (1, 0, 1))

    def test_a_flat_battery_disengages_for_good(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3], "battery": 0.0002}))
        flight.commands["auv0"] = "0 0.8 3 1"
        flight.run(40)
        _, _, depth, _, speed, engaged, _, payload, _ = flight.telemetry()[:9]
        self.assertEqual((engaged, payload), (0, 0))
        self.assertLess(depth, 1)
        self.assertLess(speed, 0.05)

    def test_the_battery_drains_by_its_size_and_its_loads(self):
        still, driven = "0 0 5 0", "0 2 5 1"
        loads = {"hotel_w": 36, "payload_w": 72, "propulsion_w": 108}
        for settings, command, drained in (
                ({}, still, 20 / 500), ({}, driven, 850 / 500),
                ({"battery_wh": 100}, still, 20 / 100),
                ({"battery_wh": 100, **loads}, still, 36 / 100),
                ({"battery_wh": 1000, **loads}, driven, 972 / 1000)):
            with self.subTest(settings, command=command):
                flight = self.fly(world_of(auv0={"start": [0, 0, 5], **settings}))
                flight.commands["auv0"] = command
                flight.run(1)
                before = flight.telemetry()[6]
                flight.run(36)
                self.assertAlmostEqual(before - flight.telemetry()[6], drained / 100, delta=5e-6)

    def test_each_vehicle_has_its_own_battery(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3], "battery_wh": 0.1},
                                   auv1={"start": [0, 20, 3]}))
        flight.commands = {"auv0": "0 0.8 3 1", "auv1": "0 0.8 3 1"}
        flight.run(40)
        self.assertEqual(flight.telemetry("auv0")[5:7], [0, 0])
        self.assertEqual(flight.telemetry("auv1")[5], 1)
        self.assertGreater(flight.telemetry("auv1")[6], 0.99)

    def torpedo(self, current=(0, 0), **settings):
        start = {"kind": "TorpedoAUV", "start": [0, 0, 5], **settings}
        return self.fly({**world_of(auv0=start), "current": list(current)})

    def test_a_torpedo_reaches_the_yaw_the_speed_and_the_depth(self):
        for wanted in (3 * EAST, 1.5, 12), (EAST / 2, 1.0, 2), (2 * EAST, TorpedoAUV.MAX_SPEED, 5), (0, 1.2, 0):
            with self.subTest(wanted):
                flight = self.torpedo()
                flight.commands["auv0"] = "{} {} {} 1".format(*wanted)
                flight.run(90)
                for _ in range(20):
                    flight.run(1)
                    _, _, depth, yaw, speed, engaged = flight.telemetry()[:6]
                    self.assertAlmostEqual(math.remainder(yaw - wanted[0], math.tau), 0, delta=0.02)
                    self.assertAlmostEqual(speed, wanted[1], delta=0.05)
                    self.assertAlmostEqual(depth, max(wanted[2], 0.4), delta=0.2)
                    self.assertEqual(engaged, 1)

    def test_a_torpedo_keeps_the_speed_it_steers_at(self):
        flight = self.torpedo()
        flight.commands["auv0"] = f"{EAST} 0.1 5 0"
        flight.run(60)
        self.assertAlmostEqual(flight.telemetry()[4], TorpedoAUV.MIN_SPEED, delta=0.05)
        self.assertAlmostEqual(flight.telemetry()[3], EAST, delta=0.02)

    def test_a_torpedo_at_speed_zero_floats_up_and_drifts_and_does_not_steer(self):
        flight = self.torpedo(current=(0, 0.3))
        flight.commands["auv0"] = f"{EAST} 0 5 0"
        flight.run(20)
        self.assertGreater(flight.telemetry()[2], 1)
        flight.run(40)
        north, east, depth, yaw, speed = flight.telemetry()[:5]
        self.assertAlmostEqual(speed, 0.3, delta=0.02)
        self.assertGreater(east, 14)
        self.assertLess(abs(north), 0.1)
        self.assertAlmostEqual(depth, 0.4, delta=0.1)
        self.assertLess(math.remainder(yaw, math.tau), 0.02)

    def drifted(self, kind, depth, seconds, *action, current=(0, 0, 0)):
        ocean = FakeOcean(bridge.scenario_of(world_of(auv0={"kind": kind,
                                                            "start": [0, 0, depth]})))
        ocean.act("auv0", action)
        ocean.set_ocean_currents("auv0", current)
        for _ in range(round(seconds * bridge.TICKS)):
            ocean.tick()
        return ocean.bodies["auv0"]

    def test_the_stand_in_vessel_moves_as_holooceans_was_measured_to(self):
        after = functools.partial(self.drifted, "SurfaceVessel", 0)
        for thrust, speed, turn in ((100, 0.30, 2.4), (300, 0.90, 7.2), (1000, 2.97, 24.1),
                                    (1500, 4.43, 36.2)):
            with self.subTest(thrust=thrust):
                self.assertAlmostEqual(after(20, thrust, thrust)[4], speed, delta=0.02)
                self.assertAlmostEqual(-math.degrees(after(20, thrust, -thrust)[7]), turn,
                                       delta=0.2)
                self.assertAlmostEqual(-math.degrees(after(20, thrust, 0)[7]), turn / 2,
                                       delta=0.1)
        for current, drift in (2.5, 0.02), (5, 0.08), (7.5, 0.18), (10, 0.32), (15, 0.70):
            with self.subTest(current=current):
                self.assertAlmostEqual(after(20, 0, 0, current=(0, current, 0))[5], drift,
                                       delta=0.03)

    def test_a_positive_pitch_in_holoocean_is_nose_down(self):
        reading = [0.0] * 16 + [10.0, 0.0]
        self.assertAlmostEqual(bridge.state_of(reading, [0, 0]).pitch, -math.radians(10))

    def test_the_stand_in_torpedo_moves_as_holooceans_was_measured_to(self):
        after = functools.partial(self.drifted, "TorpedoAUV", 50)
        for thrust, speed, turn in (20, 0.68, 3.7), (50, 1.58, 9.5), (100, 3.13, 11.6):
            with self.subTest(thrust=thrust):
                self.assertAlmostEqual(after(40, 0, 0, 0, 0, thrust)[4], speed, delta=0.06)
                clockwise = -math.degrees(after(40, 0, 30, 0, -30, thrust)[7])
                self.assertAlmostEqual(clockwise, turn, delta=1.1)
        for current, drift in (5, 0.11), (7.5, 0.24), (10, 0.41):
            with self.subTest(current=current):
                still = (0, 0, 0, 0, 0)
                self.assertAlmostEqual(after(15, *still, current=(0, current, 0))[5], drift,
                                       delta=0.02)
        for thrust, current, clockwise, delta in (50, 5, 11, 7), (50, 10, 51, 3), (0, 10, -15, 3):
            with self.subTest(thrust=thrust, current=current):
                turned = -math.degrees(after(15, 0, 0, 0, 0, thrust, current=(0, -current, 0))[3])
                self.assertAlmostEqual(turned, clockwise, delta=delta)
        self.assertLess(after(5, 15, 0, 0, 0, 50)[8], 0)
        self.assertGreater(after(5, 0, 0, 15, 0, 50)[8], 0)

    def test_a_torpedo_holds_its_yaw_and_depth_in_the_demos_current(self):
        for yaw in range(4):
            with self.subTest(yaw=yaw):
                flight = self.torpedo(current=(-0.1, 0.25), yaw=yaw)
                flight.commands["auv0"] = f"{yaw} {TorpedoAUV.MIN_SPEED} 5 0"
                for _ in range(90):
                    flight.run(1)
                    self.assertAlmostEqual(flight.telemetry()[2], 5, delta=0.9)
                self.assertAlmostEqual(flight.telemetry()[3], yaw, delta=0.1)

    def test_a_torpedo_held_up_by_the_seabed_still_climbs_away_from_it(self):
        flight = self.torpedo(start=[0, 0, 9])
        speak = flight.ocean.each_tick

        def rest_on_the_seabed():
            body = flight.ocean.bodies["auv0"]
            body[2] = max(body[2], -9)
            speak()

        flight.ocean.each_tick = rest_on_the_seabed
        flight.commands["auv0"] = "0 1 10 0"
        flight.run(300)
        flight.commands["auv0"] = "0 1 5 0"
        flight.run(60)
        self.assertAlmostEqual(flight.telemetry()[2], 5, delta=0.9)

    def test_a_torpedo_holds_its_depth_at_its_slowest(self):
        flight = self.torpedo()
        flight.commands["auv0"] = f"0 {TorpedoAUV.MIN_SPEED} 5 0"
        for _ in range(180):
            flight.run(1)
            self.assertAlmostEqual(flight.telemetry()[2], 5, delta=0.9)
        self.assertAlmostEqual(flight.telemetry()[2], 5, delta=0.2)

    def test_tells_each_core_how_its_vehicle_turns_and_the_current(self):
        flight = self.fly({**world_of(auv0={"kind": "TorpedoAUV", "start": [0, 0, 3]},
                                      auv1={"start": [0, 20, 3]},
                                      auv2={"kind": "SurfaceVessel", "start": [0, 40, 0]}),
                           "current": [-0.1, 0.25]})
        flight.commands = {"auv0": "0 1 3 0", "auv1": "0 1 3 0", "auv2": "0 1 - 0"}
        flight.run(1)
        for name, kind in ("auv0", TorpedoAUV), ("auv1", HoveringAUV), ("auv2", SurfaceVessel):
            self.assertEqual(flight.telemetry(name)[9:14],
                             [kind.MIN_SPEED, kind.MAX_SPEED, kind.YAW_RATE, -0.1, 0.25])

    def test_turns_at_least_as_fast_as_it_tells(self):
        for kind, start, depths in ((TorpedoAUV, 10, (2, 10, 20)), (HoveringAUV, 10, (2, 10, 20)),
                                    (SurfaceVessel, 0, ("-",))):
            for yaw, depth in itertools.product((-3, 3), depths):
                with self.subTest(kind.__name__, yaw=yaw, depth=depth):
                    flight = self.fly(world_of(auv0={"kind": kind.__name__,
                                                     "start": [0, 0, start]}))
                    flight.commands["auv0"] = f"0 {kind.MIN_SPEED} {depth} 0"
                    flight.run(20)
                    flight.commands["auv0"] = f"{yaw} {kind.MIN_SPEED} {depth} 0"
                    flight.run(3)
                    before = flight.telemetry()[3]
                    flight.run(2)
                    turned = abs(math.remainder(flight.telemetry()[3] - before, math.tau))
                    self.assertGreaterEqual(turned / 2, kind.YAW_RATE)

    def test_a_torpedo_makes_itself_safe_on_the_surface(self):
        for fault, settings, engaged in ((silence, {}, 1), (stop, {}, 0), (nobody_commands, {}, 1),
                                         (wait_for_the_flat_battery, {"battery": 0.004}, 0)):
            with self.subTest(fault.__name__):
                flight = self.torpedo(start=[0, 0, 15], **settings)
                flight.commands["auv0"] = f"{EAST} 1.5 15 1"
                flight.run(30)
                fault(flight)
                flight.run(1.1)
                self.assertEqual(flight.ocean.actions["auv0"], [0] * 5)
                flight.run(120)
                self.assertEqual(flight.ocean.actions["auv0"], [0] * 5)
                flight.commands.setdefault("auv0", "nan 0 0 0")
                flight.run(0.5)
                _, _, depth, _, speed, told, _, payload, connected = flight.telemetry()[:9]
                self.assertEqual((told, payload, connected), (engaged, 0, 1))
                self.assertLess(depth, 1)
                self.assertLess(speed, 0.05)

    def vessel(self, current=(0, 0), **settings):
        start = {"kind": "SurfaceVessel", "start": [0, 0, 0], **settings}
        return self.fly({**world_of(auv0=start), "current": list(current)})

    def test_a_surface_vessel_reaches_the_yaw_and_the_speed(self):
        for wanted, speed in (3 * EAST, 1.5), (EAST / 2, 0.3), (2 * EAST, 9), (EAST, 0):
            with self.subTest(yaw=wanted, speed=speed):
                flight = self.vessel()
                flight.commands["auv0"] = f"{wanted} {speed} - 1"
                flight.run(60)
                for _ in range(20):
                    flight.run(1)
                    _, _, deep, yaw, over_ground, engaged, _, payload, connected = (
                        flight.telemetry()[:9])
                    self.assertAlmostEqual(math.remainder(yaw - wanted, math.tau), 0, delta=0.02)
                    self.assertAlmostEqual(over_ground, min(speed, SurfaceVessel.MAX_SPEED),
                                           delta=0.05)
                    self.assertEqual((deep, engaged, payload, connected), (0, 1, 1, 1))

    def test_a_surface_vessel_turns_on_the_spot(self):
        flight = self.vessel()
        flight.commands["auv0"] = f"{2 * EAST} 0 - 0"
        for _ in range(60):
            flight.run(0.5)
            north, east, _, yaw = flight.telemetry()[:4]
            self.assertLess(yaw, 2 * EAST + 0.02)
        self.assertAlmostEqual(yaw, 2 * EAST, delta=0.02)
        self.assertLess(math.hypot(north, east), 0.1)

    def test_a_surface_vessel_turns_the_short_way(self):
        flight = self.vessel(yaw=3)
        flight.commands["auv0"] = "-3 0 - 0"
        flight.run(8)
        self.assertAlmostEqual(flight.telemetry()[3], math.tau - 3, delta=0.02)

    def test_a_surface_vessel_is_soon_at_its_speed(self):
        flight = self.vessel()
        flight.commands["auv0"] = "0 1.5 - 0"
        flight.run(1.5)
        self.assertGreater(flight.telemetry()[4], 1.4)

    def test_a_surface_vessel_keeps_most_of_its_speed_in_a_large_turn(self):
        flight = self.vessel()
        flight.commands["auv0"] = f"0 {SurfaceVessel.MAX_SPEED} - 0"
        flight.run(10)
        flight.commands["auv0"] = f"3 {SurfaceVessel.MAX_SPEED} - 0"
        for _ in range(40):
            flight.run(0.5)
            self.assertGreater(flight.telemetry()[4], 0.8 * SurfaceVessel.MAX_SPEED)

    def test_a_surface_vessel_that_needs_all_its_thrust_still_turns(self):
        flight = self.vessel(current=(0.7, 0))
        flight.commands["auv0"] = f"{EAST} {SurfaceVessel.MAX_SPEED} - 0"
        flight.run(5)
        self.assertGreater(flight.telemetry()[3], 5 * SurfaceVessel.YAW_RATE / 2)

    def test_a_surface_vessel_stops_and_holds_its_yaw_while_it_drifts(self):
        for fault, settings, engaged in ((silence, {}, 1), (stop, {}, 0), (nobody_commands_a_vessel, {}, 1),
                                         (wait_for_the_flat_battery, {"battery": 0.006}, 0)):
            with self.subTest(fault.__name__):
                flight = self.vessel(current=(0, 0.3), **settings)
                flight.commands["auv0"] = f"{2 * EAST} 1.5 - 1"
                flight.run(30)
                fault(flight)
                flight.run(60)
                flight.commands.setdefault("auv0", "nan 0 - 0")
                flight.run(0.5)
                before = flight.telemetry()
                flight.run(10)
                north, east, _, yaw, _, told, _, payload, connected = flight.telemetry()[:9]
                self.assertEqual((told, payload, connected), (engaged, 0, 1))
                self.assertAlmostEqual(north - before[0], 0, delta=0.1)
                self.assertAlmostEqual(east - before[1], 3, delta=0.2)
                self.assertAlmostEqual(yaw, 2 * EAST, delta=0.02)

    def test_vehicles_of_every_kind_share_a_world(self):
        flight = self.fly(world_of(auv0={"kind": "TorpedoAUV", "start": [0, 0, 3]},
                                   auv1={"start": [0, 20, 3]},
                                   usv1={"kind": "SurfaceVessel", "start": [0, 40, 0]},
                                   usv2={"kind": "SurfaceVessel", "start": [0, 60, 0]}))
        flight.commands = {"auv0": "0 1 3 0", "auv1": "0 0 3 0", "usv1": "0 1 - 0",
                           "usv2": f"{2 * EAST} 1 - 0"}
        flight.run(30)
        self.assertGreater(flight.telemetry("auv0")[0], 20)
        self.assertLess(abs(flight.telemetry("auv1")[0]), 0.1)
        self.assertGreater(flight.telemetry("usv1")[0], 20)
        self.assertLess(flight.telemetry("usv2")[0], -10)

    def with_target(self, vehicles, **settings):
        return self.fly({**world_of(**vehicles), "current": [-0.1, 0.25],
                         "target": {"center": [0, 0], "radius": 100, **settings}})

    def test_a_target_wanders_about_its_area_at_its_speed(self):
        tracks = []
        for seed in (1, 1, 2):
            flight = self.with_target({"auv0": {"start": [0, 0, 1], "detector_range": 9}},
                                      center=[200, -100], radius=30, start=[220, -100],
                                      speed=1, seed=seed)
            flight.track = io.StringIO()
            flight.run(400)
            places = [line.split(",")[2:4] for line in flight.track.getvalue().splitlines()
                      if ",target," in line]
            tracks.append([(float(north) - 200, float(east) + 100) for north, east in places])
        self.assertEqual(tracks[0], tracks[1])
        self.assertNotEqual(tracks[0], tracks[2])
        for track in tracks[1:]:
            self.assertEqual(track[0], (20, 0))
            to_swing_round = 2 / SurfaceVessel.YAW_RATE
            self.assertLess(max(math.hypot(*place) for place in track), 30 + to_swing_round)
            for axis in range(2):
                self.assertGreater(max(place[axis] for place in track), 10)
                self.assertLess(min(place[axis] for place in track), -10)
            for before, after in itertools.pairwise(track[5:]):
                self.assertAlmostEqual(math.dist(before, after), 1, delta=0.1)

    def test_a_target_turns_by_up_to_45_degrees_both_ways(self):
        target = Target(center=[0, 0], radius=100)
        turns = []
        for _ in range(100):
            before = target.course
            target.turn(State(north=0, east=0, depth=0, yaw=0))
            turns.append(math.degrees(target.course - before))
        self.assertTrue(-45 <= min(turns) < -35 and 35 < max(turns) <= 45, turns)

    def test_each_vehicle_reports_the_target_while_it_is_in_its_own_range(self):
        flight = self.with_target({"near": {"start": [0, 10, 40], "detector_range": 30},
                                   "far": {"start": [0, 60, 1], "detector_range": 30},
                                   "blind": {"start": [0, -10, 1]}}, speed=0)
        flight.commands = {"near": "0 0 40 0", "far": f"{3 * EAST} 2 1 0", "blind": "0 0 1 0"}
        flight.run(2)
        nothing = [0] * 5
        sighted, north, east, _, speed = flight.telemetry("near")[14:]
        self.assertEqual((sighted, speed), (1, 0))
        self.assertLess(math.hypot(north, east), 0.1)
        self.assertEqual(flight.telemetry("far")[14:], nothing)
        flight.run(25)
        self.assertEqual(flight.telemetry("far")[14], 1)
        flight.run(30)
        self.assertEqual(flight.telemetry("far")[14:], nothing)
        self.assertEqual(flight.telemetry("blind")[14:], nothing)

    def test_reports_the_targets_course_and_speed_over_the_ground(self):
        flight = self.with_target({"auv0": {"start": [0, 0, 1], "detector_range": 200}}, speed=1)
        flight.commands["auv0"] = "0 0 1 0"
        flight.run(8)
        before = flight.telemetry()[14:]
        flight.run(1)
        after = flight.telemetry()[14:]
        self.assertAlmostEqual(after[4], 1, delta=0.05)
        way = math.atan2(after[2] - before[2], after[1] - before[1])
        self.assertAlmostEqual(math.remainder(after[3] - way, math.tau), 0, delta=0.05)

    def test_no_core_and_no_stop_reaches_the_target(self):
        flight = self.with_target({"auv0": {"start": [0, 0, 1], "detector_range": 200}}, speed=1)
        flight.commands["auv0"] = "0 0 1 0"
        stop(flight)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            flight.cores["auv0"].send(b"v4 target 0 0 0 0")
            flight.run(10)
        self.assertIn("no vehicle 'target' here, only auv0", said.getvalue())
        self.assertAlmostEqual(flight.telemetry()[18], 1, delta=0.05)

    def test_a_target_that_is_lost_is_not_reported(self):
        flight = self.with_target({"auv0": {"start": [0, 0, 1], "detector_range": 200}})
        flight.commands["auv0"] = "0 0 1 0"
        flight.run(1)
        self.assertEqual(flight.telemetry()[14], 1)
        speak = flight.ocean.each_tick

        def lose_it_after_a_second():
            if flight.ocean.time > 2:
                flight.ocean.bodies["target"] = [math.nan] * 10
            speak()

        flight.ocean.each_tick = lose_it_after_a_second
        flight.run(2)
        self.assertEqual(flight.telemetry()[14:], [0] * 5)

    def test_each_core_drives_its_own_vehicle(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}, auv1={"start": [0, 20, 3]}))
        flight.commands = {"auv0": "0 0.5 3 0", "auv1": f"{2 * EAST} 0.5 3 0"}
        flight.run(30)
        self.assertGreater(flight.telemetry("auv0")[0], 5)
        self.assertLess(flight.telemetry("auv1")[0], -3)

    def test_follows_one_core_until_it_falls_silent(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        flight.commands["auv0"] = "0 0 3 0"
        flight.run(1)
        second = flight.core()
        self.addCleanup(second.close)
        second.send(b"v4 auv0 0 0.8 3 1")
        flight.run(0.5)
        self.assertFalse(flight.link.vehicles["auv0"].payload)
        flight.commands.clear()
        flight.run(2)
        second.send(b"v4 auv0 0 0.8 3 1")
        flight.run(0.5)
        self.assertTrue(flight.link.vehicles["auv0"].payload)

    def test_a_yaw_just_short_of_a_whole_turn_is_not_rounded_past_it(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        flight.commands["auv0"] = "nan 0 3 0"
        a_hair_left_of_north = 1e-9
        flight.ocean.bodies["auv0"][3] = a_hair_left_of_north
        flight.run(0.1)
        yaw = flight.telemetry()[3]
        self.assertTrue(6 < yaw < math.tau, yaw)

    def test_refuses_what_is_not_a_command_and_says_so_once(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        self.assertEqual(flight.link.socket.getsockname()[0], "127.0.0.1")
        in_degrees = b"auv0 90 0 0 0"
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            for bad in (b"", b"v4 auv0 1 2", b"v4 auv0 x 0 0 0", b"\xff", b"x" * 2000,
                        in_degrees,
                        b"v4 auv9 0 0 0 0"):
                flight.cores["auv0"].send(bad)
                flight.run(0.1)
        self.assertIsNone(flight.telemetry())
        self.assertEqual(said.getvalue().count("not a command"), 1)
        self.assertIn("no vehicle 'auv9' here, only auv0", said.getvalue())

    def test_reads_on_after_an_error_that_windows_raises_for_a_long_datagram_or_a_core_that_left(self):
        link = bridge.Link({"auv0": HoveringAUV()}, 0)
        self.addCleanup(link.socket.close)
        good = (b"v4 auv0 1.5 1 5 0", ("127.0.0.1", 1))
        with unittest.mock.patch.object(link, "socket") as windows:
            windows.recvfrom.side_effect = [OSError, ConnectionResetError, good, BlockingIOError]
            link.receive()
        self.assertEqual(link.vehicles["auv0"].setpoints.yaw, 1.5)

    def test_refuses_a_core_that_knows_a_depth_where_its_vehicle_has_none_or_the_reverse(self):
        for kind, start, known, advice in (("SurfaceVessel", 0, "0", "plugins: surface }' in its platform file"),
                                           ("TorpedoAUV", 3, "-", "must not say 'plugins: surface'")):
            with self.subTest(kind):
                flight = self.fly(world_of(auv0={"kind": kind, "start": [0, 0, start]}))
                flight.commands["auv0"] = f"0 1 {known} 0"
                said = io.StringIO()
                with contextlib.redirect_stdout(said):
                    flight.run(5)
                self.assertIsNone(flight.telemetry())
                self.assertEqual(flight.ocean.bodies["auv0"][0], flight.world["origin"][0])
                self.assertEqual(said.getvalue().count(advice), 1)

    def test_flies_on_under_a_flood_of_junk(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        port = flight.link.socket.getsockname()[1]
        junk = ("import socket; junk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)\n"
                f"while True: junk.sendto(b'junk', ('127.0.0.1', {port}))")
        flood = subprocess.Popen([sys.executable, "-c", junk])
        self.addCleanup(flood.wait)
        self.addCleanup(flood.kill)
        while not flight.link.refused:
            flight.run(0.1)
        start = time.monotonic()
        flight.run(10)
        self.assertLess(time.monotonic() - start, 5)
        self.assertEqual(len(flight.link.refused), 1)

    def test_takes_every_shipped_world_file(self):
        shipped = {file.name: json.loads(file.read_text())
                   for file in pathlib.Path(bridge.__file__).parent.glob("*.json")}
        self.assertLessEqual({"world.json", "torpedo.json", "surface.json", "two.json"}, {*shipped})
        for name, world in shipped.items():
            with self.subTest(name):
                bridge.check(world)

    def test_names_what_is_wrong_in_a_world_file(self):
        good = {**world_of(auv0={"start": [0, 0, 3]}), "port": 7500}
        bridge.check(good)
        bridge.check({**good, "current": [0.1, -0.2]})
        for change, said in (({"prot": 1}, "only these"), ({"port": 0}, "'port'"),
                             ({"current": [0]}, "'current'"),
                             ({"current": [1.5, 1.5]}, "auv0: a HoveringAUV .* at most 2.0 m/s"),
                             ({"current": [0.3, 0.3], "vehicles": {
                                 "auv1": {"start": [0, 0, 3], "kind": "TorpedoAUV"}}},
                              "auv1: a TorpedoAUV .* at most 0.4 m/s"),
                             ({"current": [0.5, 0.5], "vehicles": {
                                 "usv1": {"start": [0, 0, 0], "kind": "SurfaceVessel"}}},
                              "usv1: a SurfaceVessel .* at most 0.7 m/s"),
                             ({"modem": {}}, "needs a second vehicle"),
                             ({"vehicles": {}}, "no vehicle"),
                             ({"vehicles": {"auv 0": {"start": [0, 0, 3]}}}, "'auv 0'"),
                             ({"vehicles": {"a": {}}}, "a needs 'start'"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "kind": "Torpedo"}}},
                              "a: 'kind' must be HoveringAUV or TorpedoAUV or SurfaceVessel"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "kind": "SurfaceVessel"}}},
                              "a: a SurfaceVessel starts at depth 0"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "batery": 1}}}, "'batery'"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "yaw": 90}}}, "in radians"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "heading": 1}}}, "'heading'"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "battery": 2}}}, "0 to 1"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "battery_wh": 0}}},
                              "a: 'battery_wh' must be more than 0"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "hotel_w": "20"}}},
                              "a: 'hotel_w' must be a number"),
                             ({"vehicles": {"a": {"start": [0, 0, 3], "payload_w": -1}}},
                              "a: 'payload_w' must not be negative")):
            with self.subTest(change), self.assertRaisesRegex(SystemExit, said):
                bridge.check({**good, **change})

    def test_names_what_is_wrong_with_a_modem(self):
        good = {**world_of(auv0={"start": [0, 0, 3]}, auv1={"start": [9, 0, 3]}), "port": 7500}
        for modem in {}, {"frame": 200, "rate": 5400.5, "range": 300}:
            bridge.check({**good, "modem": modem})
        for modem, said in (([], "only these"), ({"loss": 0}, "only these"),
                            ({"range": "1 km"}, "must be a number"),
                            ({"frame": 31}, "32 to 200"), ({"frame": 201}, "32 to 200"),
                            ({"frame": 64.0}, "whole number"), ({"rate": 0.5}, "at least 1 bit/s"),
                            ({"range": 0}, "'range' must be more than 0")):
            with self.subTest(modem), self.assertRaisesRegex(SystemExit, said):
                bridge.check({**good, "modem": modem})

    def test_names_what_is_wrong_with_a_target(self):
        target = {"center": [0, 0], "radius": 100}
        scout = {"start": [0, 0, 3], "detector_range": 50}
        good = {**world_of(auv0=scout), "port": 7500, "target": target}
        bridge.check(good)
        bridge.check({**good, "target": {**target, "start": [60, 80], "speed": 0, "seed": -3}})
        for change, said in (({"target": []}, "'target' needs 'center' and 'radius'"),
                             ({"target": {"center": [0, 0]}}, "'target' needs 'center' and"),
                             ({"target": {**target, "sped": 1}}, "only these"),
                             ({"target": {**target, "center": 0}}, "'center' must be"),
                             ({"target": {**target, "start": [0, 0, 0]}}, "'start' must be"),
                             ({"target": {**target, "speed": "1"}}, "must be numbers"),
                             ({"target": {**target, "seed": 1.5}}, "'seed' must be a whole"),
                             ({"target": {**target, "speed": 3.1}}, "'speed' must be 0 to 3.0"),
                             ({"target": {**target, "speed": -1}}, "'speed' must be 0 to 3.0"),
                             ({"target": {**target, "radius": 4}}, "10 s at its 'speed'"),
                             ({"target": {**target, "radius": 0, "speed": 0}}, "more than 0"),
                             ({"target": {**target, "start": [80, 80]}}, "within 'radius'"),
                             ({"vehicles": {"auv0": {"start": [0, 0, 3]}}}, "a vehicle with a"),
                             ({"vehicles": {"target": scout}}, "no vehicle can have that name"),
                             ({"vehicles": {"auv0": {**scout, "detector_range": 0}}},
                              "auv0: 'detector_range' must be more than 0")):
            with self.subTest(change), self.assertRaisesRegex(SystemExit, said):
                bridge.check({**good, **change})
        del good["target"]
        with self.assertRaisesRegex(SystemExit, "needs a 'target' to detect"):
            bridge.check(good)
