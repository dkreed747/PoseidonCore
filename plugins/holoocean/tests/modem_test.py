import contextlib
import io
import itertools
import math
import unittest

import bridge_test
from bridge_test import STEP, Flight

SPEED_OF_SOUND = 1500


class Radio:
    def __init__(self, flight, name, size=32):
        self.flight = flight
        self.name = name
        self.size = size
        self.socket = flight.core()
        self.is_silent = False
        self.is_slow = False
        self.told = []
        self.asked = []
        self.heard = []
        speak = flight.ocean.each_tick

        def step():
            speak()
            self.listen()

        flight.ocean.each_tick = step

    def say(self, words=""):
        self.socket.send(f"v4 {self.name} modem {words}".encode())

    def listen(self):
        now = self.flight.ocean.time
        with contextlib.suppress(BlockingIOError):
            while True:
                _, word, *rest = self.socket.recv(512).decode().split()
                if word == "modem":
                    self.told = [float(each) for each in rest]
                elif word == "heard":
                    self.heard.append((now, float(rest[0]), bytes.fromhex(rest[1])))
                else:
                    self.asked.append(now)
                    if not self.is_silent and not self.is_slow:
                        self.answer(rest[0])
        if round(now / STEP) % 12 == 1:
            self.say()

    def answer(self, turn):
        frame = f"{self.name} {len(self.asked)}".encode().ljust(self.size, b"\0")
        self.say(f"{turn} {frame.hex()}")

    def heard_from(self, name):
        return [(at, air) for at, air, frame in self.heard if frame.startswith(name.encode())]


class ModemTest(unittest.TestCase):
    def sea(self, modem=None, **places):
        flight = Flight({**bridge_test.world_of(**{name: {"start": place}
                                                   for name, place in places.items()}),
                         "modem": modem or {}})
        self.addCleanup(flight.close)
        radios = [Radio(flight, name) for name in places]
        for radio in radios:
            self.addCleanup(radio.socket.close)
        return flight, *radios

    def test_a_frame_arrives_after_its_bits_and_the_time_that_sound_needs(self):
        for metres in 30, 450, 990:
            with self.subTest(metres=metres):
                flight, scout, uuv = self.sea(scout=[0, 0, 0], uuv=[0, metres, 5])
                flight.run(60)
                self.assertGreater(len(uuv.heard), 5)
                needs = 32 * 8 / 100 + metres / SPEED_OF_SOUND
                for at, air in uuv.heard_from("scout"):
                    self.assertGreaterEqual(air, needs)
                    self.assertAlmostEqual(air, needs, delta=4 * STEP)
                    asked = max(each for each in scout.asked if each < at)
                    self.assertGreaterEqual(at - asked, air)
                    self.assertAlmostEqual(at - asked, air, delta=4 * STEP)
                self.assertEqual(scout.heard_from("scout"), [])

    def test_nobody_hears_a_frame_out_of_range_and_hears_again_back_in_it(self):
        flight, scout, uuv = self.sea({"range": 100}, scout=[0, 0, 0], uuv=[0, 101, 0.5])
        flight.run(60)
        self.assertGreater(len(scout.asked), 5)
        self.assertEqual((scout.heard, uuv.heard), ([], []))
        flight.ocean.bodies["uuv"][1] += 5
        flight.run(30)
        self.assertGreater(len(scout.heard), 1)
        self.assertGreater(len(uuv.heard), 1)

    def test_robots_in_turn_all_hear_each_other_at_the_edge_of_the_range(self):
        flight, *radios = self.sea(scout1=[0, 0, 0], scout2=[0, 990, 0], uuv=[857, 495, 1])
        flight.run(180)
        for radio in radios:
            frame, turn_s = radio.told
            self.assertEqual(frame, 32)
            turns = [after - before for before, after in itertools.pairwise(radio.asked)]
            for turn in turns:
                self.assertAlmostEqual(turn, turn_s, delta=2 * STEP)
            for other in radios:
                if other is not radio:
                    self.assertGreaterEqual(len(radio.heard_from(other.name)),
                                            len(other.asked) - 1)

    def test_a_near_robot_does_not_wait_for_a_far_one(self):
        flight, _, far, near = self.sea(scout=[0, 0, 0], far=[0, 900, 5], near=[0, 30, 5])
        flight.run(20)
        self.assertLess(near.heard_from("scout")[0][1], 32 * 8 / 100 + 6 * STEP)
        self.assertGreater(far.heard_from("scout")[0][1], 32 * 8 / 100 + 930 / SPEED_OF_SOUND)

    def test_never_carries_more_than_its_rate_and_its_frame_allow(self):
        flight, scout, uuv = self.sea({"rate": 1000, "frame": 64}, scout=[0, 0, 0], uuv=[0, 30, 5])
        scout.size = 64
        uuv.size = 65
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            flight.run(60)
        self.assertEqual(scout.heard, [])
        self.assertEqual(said.getvalue().count("a frame of 65 bytes, and its modem sends 64"), 1)
        self.assertGreater(len(uuv.heard), 10)
        for _, air, frame in uuv.heard:
            self.assertEqual(len(frame), 64)
            self.assertGreaterEqual(air, 64 * 8 / 1000)

    def test_a_silent_robot_sends_nothing_and_goes_on_hearing(self):
        flight, scout, uuv = self.sea(scout=[0, 0, 0], uuv=[0, 30, 5])
        uuv.is_silent = True
        flight.run(40)
        self.assertGreater(len(uuv.asked), 3)
        self.assertEqual(scout.heard, [])
        self.assertGreater(len(uuv.heard), 3)
        uuv.is_silent = False
        flight.run(20)
        self.assertGreater(len(scout.heard), 0)

    def test_an_answer_that_comes_too_late_never_speaks_in_anothers_turn(self):
        flight, scout, uuv = self.sea(scout=[0, 0, 0], uuv=[0, 30, 5])
        scout.is_slow = True
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            for turn in range(1, 100):
                flight.run(0.5)
                scout.answer(max(1, turn // 8))
        self.assertEqual(uuv.heard, [])
        self.assertGreater(len(scout.heard), 3)
        self.assertEqual(said.getvalue().count("answers its turn to speak too late"), 1)

    def test_only_the_core_whose_turn_it_is_speaks_and_only_once(self):
        flight, scout, uuv = self.sea(scout=[0, 0, 0], uuv=[0, 30, 5])
        uuv.is_silent = True
        flight.run(1)
        stranger = flight.core()
        self.addCleanup(stranger.close)
        modems = flight.link.modems
        speak = flight.ocean.each_tick

        def all_speak():
            speak()
            stranger.send(f"v4 {modems.speaker} modem {modems.turn} {b'stranger'.hex()}".encode())
            scout.say(f"{modems.turn} {b'again'.hex()}")

        flight.ocean.each_tick = all_speak
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            flight.run(40)
        for why in ("before it greets the modem of uuv", "scout speaks in the turn of uuv",
                    "scout speaks twice in one turn"):
            self.assertEqual(said.getvalue().count(why), 1, why)
        self.assertGreater(len(uuv.heard_from("scout")), 3)
        self.assertEqual(len(uuv.heard), len(uuv.heard_from("scout")))
        self.assertEqual(scout.heard, [])

    def test_a_frame_that_the_ocean_loses_is_not_heard(self):
        flight, _, uuv = self.sea(scout=[0, 0, 0], uuv=[0, 30, 5])
        flight.ocean.send_acoustic_message = lambda *_: None
        flight.run(20)
        self.assertGreater(len(uuv.asked), 1)
        self.assertEqual(uuv.heard, [])

    def test_a_core_that_starts_again_gets_its_modem_back_and_a_second_one_does_not(self):
        flight, _, uuv = self.sea(scout=[0, 0, 0], uuv=[0, 30, 5])
        flight.run(20)
        second = Radio(flight, "uuv")
        self.addCleanup(second.socket.close)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            flight.run(20)
        self.assertIn("another Core", said.getvalue())
        self.assertEqual((second.told, second.asked), ([], []))
        uuv.say = lambda _="": None
        flight.run(20)
        self.assertGreater(len(second.heard), 0)

    def test_a_vehicle_that_does_not_know_where_it_is_is_not_heard(self):
        flight, _, uuv = self.sea(scout=[0, 0, 0], uuv=[0, 30, 5])
        flight.ocean.bodies["scout"] = [math.nan] * 10
        flight.run(30)
        self.assertEqual(uuv.heard, [])

    def test_says_why_a_vehicle_has_no_modem(self):
        flight = Flight(bridge_test.world_of(scout={"start": [0, 0, 0]}))
        self.addCleanup(flight.close)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            for words in b"v4 scout modem", b"v3 scout modem", b"v4 scout modem 1 zz", b"v4 a modem 1 00 0":
                flight.cores["scout"].send(words)
            flight.run(1)
        self.assertIn("this world file has no 'modem'", said.getvalue())
        self.assertEqual(said.getvalue().count("not a command"), 1)

    def test_the_stand_in_beacons_lose_what_holooceans_were_measured_to(self):
        flight, *_ = self.sea(a=[0, 0, 0], b=[0, 450, 0], c=[0, 225, 0])

        def heard(*sends):
            ocean = flight.ocean
            for source, to, data in sends:
                ocean.send_acoustic_message(source, to, "OWAY", data)
            messages = []
            for tick in range(1, 31):
                sensors = ocean.tick()
                messages += [(tick, name, each["AcousticBeaconSensor"])
                             for name, each in sensors.items() if "AcousticBeaconSensor" in each]
            return messages

        self.assertEqual(heard((0, 1, "first"), (0, 1, "second")),
                         [(10, "b", ["OWAY", 0, "first"])])
        self.assertEqual(heard((0, 1, "one"), (1, 0, "other")), [])
        self.assertEqual(heard((0, 2, "one"), (1, 2, "other")), [])
        self.assertEqual(len(heard((0, 1, "next"))), 1)
