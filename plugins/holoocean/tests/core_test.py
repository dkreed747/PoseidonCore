"""Flies the real Core, with the real adapter, through the bridge on the stand-in ocean."""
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

    def restart(self, file, plugins, port):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        here = pathlib.Path(folder.name)
        config = here / "config"
        shutil.copytree(CONFIG, config)
        platform = (config / file).read_text()
        for shown, local in (("host.docker.internal", "127.0.0.1"), ("7500", str(port)),
                             ("/var/lib/poseidon/state", str(here / "state"))):
            self.assertIn(shown, platform)
            platform = platform.replace(shown, local)
        (config / file).write_text(platform)
        (here / "plugins").mkdir()
        for directory, names in plugins.items():
            (here / directory).mkdir(exist_ok=True)
            for name in names:
                plugin = pathlib.Path(os.environ[name])
                (here / directory / plugin.name).symlink_to(plugin)
        (here / "state").mkdir()
        (here / "state" / "interrupted").write_text(f"0 demo\n{seen_now()}\n")
        (here / "zenoh.json5").write_text(
            "{ mode: 'peer', scouting: { multicast: { enabled: false } },"
            " listen: { endpoints: ['tcp/127.0.0.1:0'] } }")
        core = subprocess.Popen(
            [os.environ["CORE"], config / file],
            env={**os.environ, "POSEIDON_PLUGINS": str(here / "plugins"),
                 "ZENOH_CONFIG": str(here / "zenoh.json5")})
        self.addCleanup(core.wait)
        self.addCleanup(core.terminate)
