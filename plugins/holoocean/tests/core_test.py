"""Flies the real Core, with the real adapter, through the bridge on the stand-in ocean."""
import csv
import json
import math
import os
import pathlib
import shutil
import subprocess
import tempfile
import time
import unittest

import bridge_test
from bridge_test import bridge

CONFIG = pathlib.Path(__file__).parents[3] / "deploy/config"
UNDERWATER = {"plugins": ("ADAPTER", "BEHAVIORS")}
SURFACE = {"surface": ("SURFACE_ADAPTER", "SURFACE_BEHAVIORS")}

PAST_THE_TARGET = """
poseidon: 1
tree: past-the-target
root:
  type: LocalMoveToWaypoint
  ports: { target: { north: 40, east: 0 }, speed: 2 }
"""


def seen_now():
    boot = pathlib.Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    return f"seen {int(time.time())} {int(time.clock_gettime(time.CLOCK_BOOTTIME))} {boot}"


def shipped(file, **starts):
    world = json.loads((pathlib.Path(bridge.__file__).parent / file).read_text())
    for name, start in starts.items():
        world["vehicles"][name]["start"] = start
    return world


class CoreTest(unittest.TestCase):
    def test_brings_the_vehicle_home_after_a_restart(self):
        self.come_home(shipped("world.json", auv1=[8, 0, 3]),
                       {"auv1": ("holoocean.yaml", UNDERWATER, (0, 0))})

    def test_a_torpedo_and_a_surface_vessel_turn_and_come_home_in_one_world(self):
        self.come_home(shipped("two.json", auv1=[20, 0, 3], usv1=[20, -20, 0]),
                       {"auv1": ("holoocean.yaml", UNDERWATER, (0, 0)),
                        "usv1": ("holoocean-surface.yaml", SURFACE, (0, -20))})

    def test_a_mission_reports_the_target_only_while_it_is_in_range(self):
        world = {**bridge_test.world_of(auv1={"kind": "SurfaceVessel", "start": [0, 0, 0],
                                              "detector_range": 10}),
                 "target": {"center": [20, 5], "radius": 50, "speed": 0}}
        link = bridge.Link(bridge.vehicles_of(world), 0)
        self.addCleanup(link.socket.close)
        here = self.site(SURFACE)
        (here / "mission.yaml").write_text(PAST_THE_TARGET)
        (here / "platform.yaml").write_text(
            "core: { plugins: surface, track: [nav.position, detector.contact], real_time: true }\n"
            f"holoocean: {{ host: 127.0.0.1, port: {link.socket.getsockname()[1]},"
            " geo_origin: { latitude: 60, longitude: 5 } }\n")
        ocean = bridge_test.FakeOcean(bridge.scenario_of(world), seconds=90)
        core = self.start(here, here / "mission.yaml", here / "track.csv",
                          here / "platform.yaml")

        def pace():
            time.sleep(bridge_test.STEP)
            if core.poll() is not None:
                raise bridge_test.Done

        ocean.each_tick = pace
        with self.assertRaises(bridge_test.Done):
            bridge.run(ocean, world, link)
        self.assertEqual(core.poll(), 0, "the mission did not succeed")
        with (here / "track.csv").open() as file:
            rows = list(csv.DictReader(file))
        sighted = [row for row in rows if row["detector.contact.id"]]
        for row in sighted:
            self.assertAlmostEqual(float(row["detector.contact.position.latitude"]),
                                   60 + 20 / 111_400, delta=1e-5)
        norths = [float(row["nav.position.north"]) for row in sighted]
        self.assertAlmostEqual(norths[0], 20 - math.sqrt(75), delta=1)
        most_in_a_second = 2.5
        self.assertAlmostEqual(norths[-1], 20 + math.sqrt(75), delta=1 + most_in_a_second)
        self.assertEqual((rows[0]["detector.contact.id"], rows[-1]["detector.contact.id"]),
                         ("", ""))

    def test_two_cores_hear_each_other_by_sound_until_they_are_out_of_range(self):
        world = {**shipped("two.json"), "modem": {"rate": 2000, "range": 100}}
        link = bridge.Link(bridge.vehicles_of(world), 0, modem=world["modem"])
        self.addCleanup(link.socket.close)
        ocean = bridge_test.FakeOcean(bridge.scenario_of(world), seconds=90)
        port = link.socket.getsockname()[1]
        logs = [self.restart(file, plugins, port, by_sound=vehicle) / "log"
                for file, plugins, vehicle in (("holoocean.yaml", UNDERWATER, "auv1"),
                                               ("holoocean-surface.yaml", SURFACE, "usv1"))]
        away = []

        def all_say(words):
            return all(f"link sound: {words} robot {other}" in log.read_text()
                       for log, other in zip(logs, (2, 1)))

        def pace():
            time.sleep(bridge_test.STEP)
            if not away and all_say("hears"):
                away.append(ocean.time)
            if away:
                ocean.bodies["usv1"][1] = 200
                if all_say("no longer hears"):
                    raise bridge_test.Done

        ocean.each_tick = pace
        with self.assertRaises(bridge_test.Done):
            bridge.run(ocean, world, link)
        said = "".join(log.read_text() for log in logs)
        self.assertTrue(all_say("no longer hears"), said)
        self.assertLess(ocean.time, 80, said)

    def come_home(self, world, cores):
        """Restarts the Cores that were flying the world's vehicles. Their fallback trees fly home."""
        link = bridge.Link(bridge.vehicles_of(world), 0)
        self.addCleanup(link.socket.close)
        ocean = bridge_test.FakeOcean(bridge.scenario_of(world), seconds=90)
        away = {name: home for name, (_, _, home) in cores.items()}

        def pace():
            time.sleep(bridge_test.STEP)
            for name, (north, east) in list(away.items()):
                x, y, z = ocean.bodies[name][:3]
                if math.hypot(x - north, -y - east) < 2 and -z < 1:
                    del away[name]
            if not away:
                raise bridge_test.Done

        ocean.each_tick = pace
        for file, plugins, _ in cores.values():
            self.restart(file, plugins, link.socket.getsockname()[1])
        with self.assertRaises(bridge_test.Done):
            bridge.run(ocean, world, link)
        self.assertEqual(away, {}, "did not come home")

    def site(self, plugins):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        here = pathlib.Path(folder.name)
        (here / "plugins").mkdir()
        for directory, names in plugins.items():
            (here / directory).mkdir(exist_ok=True)
            for name in names:
                plugin = pathlib.Path(os.environ[name])
                (here / directory / plugin.name).symlink_to(plugin)
        return here

    def start(self, here, *arguments, log=None):
        core = subprocess.Popen(
            [os.environ["CORE"], *arguments],
            env={**os.environ, "POSEIDON_PLUGINS": str(here / "plugins"),
                 "ZENOH_CONFIG": str(here / "zenoh.json5")}, stderr=log)
        self.addCleanup(core.wait)
        self.addCleanup(core.terminate)
        return core

    def restart(self, file, plugins, port, by_sound=None):
        here = self.site(plugins)
        config = here / "config"
        shutil.copytree(CONFIG, config)
        platform = (config / file).read_text()
        for shown, local in (("host.docker.internal", "127.0.0.1"), ("7500", str(port)),
                             ("/var/lib/poseidon/state", str(here / "state"))):
            self.assertIn(shown, platform)
            platform = platform.replace(shown, local)
        if by_sound:
            platform += ("links: { sound: { type: holoocean, host: 127.0.0.1, "
                         f"port: {port}, vehicle: {by_sound} }} }}\n")
        (config / file).write_text(platform)
        (here / "state").mkdir()
        (here / "state" / "interrupted").write_text(f"0 demo\n{seen_now()}\n")
        (here / "zenoh.json5").write_text(
            "{ mode: 'peer', scouting: { multicast: { enabled: false } },"
            " listen: { endpoints: ['tcp/127.0.0.1:0'] } }")
        with (here / "log").open("w") as log:
            self.start(here, config / file, log=log if by_sound else None)
        return here
