"""Flies the real Core, with the real adapter, through the bridge on the stand-in ocean."""
import json
import math
import os
import pathlib
import subprocess
import tempfile
import time
import unittest

import bridge_test
from bridge_test import bridge

FALLBACK = """
poseidon: 1
tree: come-home
root:
  type: Sequence
  ports: { memory: false }
  children:
    - type: PlatformReady
    - type: LocalMoveToWaypoint
      ports: { target: { north: 0, east: 0 }, level: { depth: 0 } }
"""


def seen_now():
    boot = pathlib.Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    return f"seen {int(time.time())} {int(time.clock_gettime(time.CLOCK_BOOTTIME))} {boot}"


def shipped(file, start):
    world = json.loads((pathlib.Path(bridge.__file__).parent / file).read_text())
    return {**bridge_test.world_of(auv1={**world["vehicles"]["auv1"], "start": start,
                                         "yaw": 0}), "current": world["current"]}


class CoreTest(unittest.TestCase):
    def test_brings_the_vehicle_home_after_a_restart(self):
        self.comes_home(bridge_test.world_of(auv1={"start": [8, 0, 3]}))

    def test_a_torpedo_reaches_a_waypoint_behind_it_in_the_demos_current(self):
        self.comes_home(shipped("torpedo.json", start=[20, 0, 3]))

    def test_a_surface_vessel_reaches_a_waypoint_behind_it_in_the_demos_current(self):
        self.comes_home(shipped("surface.json", start=[20, 0, 0]))

    def comes_home(self, world):
        """Restarts a Core that was flying the world's auv1. Its fallback tree flies home."""
        link = bridge.Link(bridge.vehicles_of(world), 0)
        self.addCleanup(link.socket.close)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        here = pathlib.Path(folder.name)
        (here / "plugins").mkdir()
        for plugin in (os.environ["BEHAVIORS"], os.environ["ADAPTER"]):
            (here / "plugins" / pathlib.Path(plugin).name).symlink_to(plugin)
        (here / "fallback.yaml").write_text(FALLBACK)
        (here / "interrupted").write_text(f"0 demo\n{seen_now()}\n")
        (here / "zenoh.json5").write_text(
            "{ mode: 'peer', scouting: { multicast: { enabled: false } },"
            " listen: { endpoints: ['tcp/127.0.0.1:0'] } }")
        (here / "platform.yaml").write_text(
            "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1,"
            " fallback: fallback.yaml, state: . }\n"
            f"holoocean: {{ host: 127.0.0.1, port: {link.socket.getsockname()[1]} }}\n")
        ocean = bridge_test.FakeOcean(bridge.scenario_of(world), seconds=90)
        body = ocean.bodies["auv1"]

        def pace():
            time.sleep(bridge_test.STEP)
            if math.hypot(body[0] - 100, body[1] - 50) < 2 and -body[2] < 1:
                raise bridge_test.Done

        ocean.each_tick = pace
        core = subprocess.Popen(
            [os.environ["CORE"], here / "platform.yaml"],
            env={**os.environ, "POSEIDON_PLUGINS": str(here / "plugins"),
                 "ZENOH_CONFIG": str(here / "zenoh.json5")})
        self.addCleanup(core.wait)
        self.addCleanup(core.terminate)
        with self.assertRaises(bridge_test.Done):
            bridge.run(ocean, world, link)
        self.assertGreater(ocean.left, 0, "the vehicle did not come home")
