"""Flies the scout and tag demo by its one command, with the real Cores, on the stand-in ocean."""
import contextlib
import json
import math
import os
import pathlib
import socket
import sys
import tempfile
import time
import types
import unittest
import unittest.mock

import bridge_test
from bridge_test import bridge

DEMO = pathlib.Path(__file__).parents[3] / "demo/scout-and-tag"
TAG_DISTANCE = 10
MOVED_SINCE_THE_REPORT = 3


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.bind(("127.0.0.1", 0))
        return udp.getsockname()[1]


class ScoutAndTagTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.here = pathlib.Path(folder.name)
        self.closest = math.inf
        self.ocean = None

    def test_one_command_flies_four_vehicles_until_the_target_is_tagged(self):
        world = json.loads((DEMO / "holoocean/world.json").read_text())
        world["target"] |= {"center": [70, -10], "radius": 30}
        self.assertEqual(self.fly(world, os.environ["CORES_PORT"]), 0, "the flight failed")
        self.assertLess(self.closest, TAG_DISTANCE + MOVED_SINCE_THE_REPORT)
        north, west = self.ocean.bodies["chaser"][:2]
        self.assertLess(math.hypot(north, west), 5, "the chaser is not home")

    def test_each_scout_counts_from_where_it_starts(self):
        world = json.loads((DEMO / "holoocean/world.json").read_text())
        for scout in "scout1", "scout2":
            north, east, _ = world["vehicles"][scout]["start"]
            self.assertIn(f"local_origin: {{ north: {north}, east: {east} }}",
                          (DEMO / f"holoocean/{scout}.yaml").read_text())

    def fly(self, world, cores_port):
        world["port"] = free_port()
        (self.here / "world.json").write_text(json.dumps(world))
        for shipped in (DEMO / "holoocean").glob("*.yaml"):
            platform = shipped.read_text()
            for shown, local in (("host.docker.internal", "127.0.0.1"), ("7500", str(world["port"]))):
                self.assertIn(shown, platform)
                platform = platform.replace(shown, local)
            (self.here / shipped.name).write_text(platform)
        arguments = ["bridge.py", str(self.here / "world.json"),
                     "--fly", str(DEMO / "fly.sh"), str(self.here / "out"), cores_port]
        with (unittest.mock.patch.dict(sys.modules,
                                       holoocean=types.SimpleNamespace(make=self.open_the_ocean)),
              unittest.mock.patch.dict(os.environ, PLATFORMS=str(self.here),
                                       POSEIDON_PLUGINS=str(self.site())),
              unittest.mock.patch("sys.argv", arguments),
              self.assertRaises(SystemExit) as ended):
            bridge.main()
        return ended.exception.code

    def site(self):
        build = pathlib.Path(os.environ["BUILD"])
        for folder, adapter in ("plugins", "adapters"), ("surface", "adapters/surface"):
            (self.here / folder).mkdir()
            (self.here / folder / "built").symlink_to(build / folder)
            for plugin in (build / adapter).glob("*.so"):
                (self.here / folder / plugin.name).symlink_to(plugin)
        return self.here / "plugins"

    @contextlib.contextmanager
    def open_the_ocean(self, scenario_cfg, show_viewport):
        self.assertTrue(show_viewport)
        self.ocean = bridge_test.FakeOcean(scenario_cfg)
        self.ocean.each_tick = self.pace
        yield self.ocean

    def pace(self):
        time.sleep(bridge_test.STEP)
        chaser, target = (self.ocean.bodies[name][:2] for name in ("chaser", "target"))
        self.closest = min(self.closest, math.dist(chaser, target))
