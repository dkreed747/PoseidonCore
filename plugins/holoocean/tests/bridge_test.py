import contextlib
import itertools
import math
import pathlib
import socket
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "bridge"))
import bridge  # noqa: E402
from vehicle import MAX_THRUST, Setpoints  # noqa: E402

STEP = 1 / bridge.TICKS


class Done(Exception):
    pass


class FakeOcean:
    """Stands in for HoloOcean: its interface and frames, and its HoveringAUV's mass, drag and
    thruster layout, as measured in HoloOcean 2.4.1, without its engine."""

    MASS, INERTIA = 31.0, 2.5

    def __init__(self, scenario, seconds=math.inf):
        # [x, y, z, yaw, vx, vy, vz, yaw rate], metres, radians, z up, counterclockwise
        self.bodies = {agent["agent_name"]: [*agent["location"],
                                             math.radians(agent["rotation"][2]), 0, 0, 0, 0]
                       for agent in scenario["agents"]}
        self.currents = {}
        self.actions = {}
        self.left = seconds * bridge.TICKS
        self.each_tick = lambda: None

    def set_ocean_currents(self, name, velocity):
        self.currents[name] = velocity

    def act(self, name, action):
        assert len(action) == 8 and all(abs(each) <= MAX_THRUST for each in action)
        self.actions[name] = action

    def tick(self):
        self.left -= 1
        if self.left < 0:
            raise Done
        self.each_tick()
        for name, force in self.actions.items():
            self.move(self.bodies[name], force, self.currents[name])
        sensors = {}
        for name, (x, y, z, yaw, vx, vy, vz, rate) in self.bodies.items():
            sensors[name] = {"DynamicsSensor":
                             [0, 0, 0, vx, vy, vz, x, y, z, 0, 0, 0, 0, 0, rate, 0, 0,
                              math.degrees(math.remainder(yaw, math.tau))]}
        return sensors if len(sensors) > 1 else next(iter(sensors.values()))

    def move(self, body, force, current):
        yaw = body[3]
        forward = left = torque = 0
        # Where the level thrusters are, forward and left, and which way each pushes.
        for (along, across, side), push in zip(
                ((0.13, -0.18, 1), (0.13, 0.18, -1), (-0.15, 0.18, 1), (-0.15, -0.18, -1)),
                force[4:]):
            forward += push / math.sqrt(2)
            left += side * push / math.sqrt(2)
            torque += (along * side - across) * push / math.sqrt(2)
        thrust = (forward * math.cos(yaw) - left * math.sin(yaw),
                  forward * math.sin(yaw) + left * math.cos(yaw),
                  sum(force[:4]))
        water = [current[axis] - body[4 + axis] for axis in range(3)]
        through = math.hypot(*water)
        for axis in range(3):
            drag = 2 * through * water[axis] - self.MASS * body[4 + axis]
            body[4 + axis] += (thrust[axis] + drag) / self.MASS * STEP
        body[7] += (torque / self.INERTIA - 0.75 * body[7]) * STEP
        for axis in range(4):
            body[axis] += body[4 + axis] * STEP


def world_of(**vehicles):
    return {"world": "OpenWater", "port": 0, "origin": [100, 50], "current": [0, 0],
            "vehicles": vehicles}


class Flight:
    """A bridge on a fake ocean, and a Core's socket for each vehicle."""

    def __init__(self, world):
        self.world = world
        self.link = bridge.Link(bridge.vehicles_of(world), 0)
        self.ocean = FakeOcean(bridge.scenario_of(world))
        self.commands = {}
        self.heard = {}  # vehicle name: the last state its Core was sent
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
                    self.heard[name] = [float(each) for each in core.recv(512).split()]
        if next(self.ticks) % 3 == 0:  # ten times a second, as a Core ticks
            for name, command in self.commands.items():
                self.cores[name].send(f"{name} {command}".encode())

    def run(self, seconds):
        self.ocean.left = seconds * bridge.TICKS
        with contextlib.suppress(Done):
            bridge.run(self.ocean, self.world, self.link)

    def telemetry(self, name="auv0"):
        """The nine numbers of the last datagram the vehicle's Core was sent."""
        return self.heard.get(name)

    def close(self):
        for each in (self.link.socket, *self.cores.values()):
            each.close()


class BridgeTest(unittest.TestCase):
    def fly(self, world):
        flight = Flight(world)
        self.addCleanup(flight.close)
        return flight

    def test_reaches_the_heading_the_speed_and_the_depth(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 1]}))
        flight.commands["auv0"] = "90 0.8 5 1"
        flight.run(60)
        north, east, depth, heading, speed, engaged, _, payload, connected = flight.telemetry()
        self.assertAlmostEqual(heading, 90, delta=1)
        self.assertAlmostEqual(speed, 0.8, delta=0.05)
        self.assertAlmostEqual(depth, 5, delta=0.1)
        self.assertGreater(east, 35)
        self.assertLess(abs(north), 5)
        self.assertEqual((engaged, payload, connected), (1, 1, 0))

    def test_reports_in_the_local_frame(self):
        flight = self.fly(world_of(auv0={"start": [3, 4, 5], "heading": 270}))
        self.assertEqual(flight.ocean.bodies["auv0"][:3], [103, 46, -5])
        flight.commands["auv0"] = "nan 0 nan 0"
        flight.run(5)
        north, east, depth, heading = flight.telemetry()[:4]
        self.assertAlmostEqual(north, 3, delta=0.1)
        self.assertAlmostEqual(east, 4, delta=0.1)
        self.assertAlmostEqual(depth, 5, delta=0.1)  # not commanded: held
        self.assertAlmostEqual(heading, 270, delta=1)

    def test_turns_the_short_way(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 5], "heading": 350}))
        flight.commands["auv0"] = "20 0 5 0"
        flight.run(1.5)
        heading = flight.telemetry()[3]
        self.assertTrue(heading > 350 or heading < 21, heading)
        flight.run(20)
        self.assertAlmostEqual(flight.telemetry()[3], 20, delta=1)

    def test_a_stopped_vehicle_drifts_with_the_current(self):
        world = world_of(auv0={"start": [0, 0, 5]})
        world["current"] = [0, 0.3]
        flight = self.fly(world)
        flight.commands["auv0"] = "0 0 5 0"
        flight.run(30)
        north, east, _, _, speed = flight.telemetry()[:5]
        self.assertAlmostEqual(speed, 0.3, delta=0.01)
        self.assertGreater(east, 8)
        self.assertLess(abs(north), 0.1)

    def test_the_current_carries_a_driven_vehicle(self):
        world = world_of(auv0={"start": [0, 0, 5]})
        world["current"] = [0, 0.3]
        flight = self.fly(world)
        flight.commands["auv0"] = "0 1 5 0"
        flight.run(30)
        north, east = flight.telemetry()[:2]
        flight.run(10)
        self.assertAlmostEqual(flight.telemetry()[0] - north, 10, delta=0.3)
        self.assertAlmostEqual(flight.telemetry()[1] - east, 3, delta=0.2)

    def test_surfaces_and_stops_when_the_core_goes_silent(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 5]}))
        flight.commands["auv0"] = "0 0.8 5 1"
        flight.run(20)
        flight.commands.clear()
        flight.run(40)
        _, _, depth, _, speed, engaged, _, payload, connected = flight.telemetry()
        self.assertLess(depth, 1)
        self.assertLess(speed, 0.05)
        self.assertEqual((engaged, payload, connected), (1, 0, 1))

    def test_a_flat_battery_or_the_operator_disengages_for_good(self):
        for fault in ({"battery": 0.001, "battery_wh": 100}, {"stop_at": 5}):
            with self.subTest(fault):
                flight = self.fly(world_of(auv0={"start": [0, 0, 3], **fault}))
                flight.commands["auv0"] = "0 0.8 3 1"
                flight.run(40)
                _, _, depth, _, speed, engaged, _, payload, _ = flight.telemetry()
                self.assertEqual((engaged, payload), (0, 0))
                self.assertLess(depth, 1)
                self.assertLess(speed, 0.05)

    def test_each_core_drives_its_own_vehicle(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}, auv1={"start": [0, 20, 3]}))
        flight.commands = {"auv0": "0 0.5 3 0", "auv1": "180 0.5 3 0"}
        flight.run(30)
        self.assertGreater(flight.telemetry("auv0")[0], 5)
        self.assertLess(flight.telemetry("auv1")[0], -3)

    def test_follows_one_core_until_it_falls_silent(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        flight.commands["auv0"] = "0 0 3 0"
        flight.run(1)
        second = flight.core()
        self.addCleanup(second.close)
        second.send(b"auv0 0 0.8 3 1")
        flight.run(0.5)
        self.assertFalse(flight.link.vehicles["auv0"].payload)
        flight.commands.clear()
        flight.run(2)
        second.send(b"auv0 0 0.8 3 1")
        flight.run(0.5)
        self.assertTrue(flight.link.vehicles["auv0"].payload)

    def test_refuses_what_is_not_a_command(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 3]}))
        for bad in (b"", b"auv9 0 0 0 0", b"auv0 1 2", b"auv0 x 0 0 0", b"\xff\xfe"):
            flight.cores["auv0"].send(bad)
        flight.run(1)
        self.assertIsNone(flight.telemetry())
        with self.assertRaises(TypeError):
            bridge.vehicles_of(world_of(auv0={"start": [0, 0, 3], "batery": 1}))

    def test_a_setpoint_that_is_not_finite_counts_as_not_commanded(self):
        flight = self.fly(world_of(auv0={"start": [0, 0, 5]}))
        flight.commands["auv0"] = "inf nan -inf 0"
        flight.run(5)
        state = flight.telemetry()
        self.assertAlmostEqual(state[2], 5, delta=0.1)
        self.assertAlmostEqual(state[4], 0, delta=0.05)

    def test_every_setpoint_stays_within_the_thrusters(self):
        vehicle = bridge.vehicles_of(world_of(auv0={"start": [0, 0, 0]}))["auv0"]
        for heading, speed, depth in itertools.product((0, 179, 359), (0, 5, 1e9), (0, 1e9)):
            vehicle.command(Setpoints(heading, speed, depth))
            forces = vehicle.update(bridge.State(0, 0, 50, 10), STEP)
            self.assertLessEqual(max(map(abs, forces)), MAX_THRUST)
