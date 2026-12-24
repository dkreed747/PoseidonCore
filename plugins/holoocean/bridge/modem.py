import math

from vehicle import SILENCE_SECONDS

SENSOR = "AcousticBeaconSensor"
SPEED_OF_SOUND = 1500.0
ANSWER_SECONDS = 0.2
SPARE_SECONDS = 0.1
LEAST_FRAME = 32
MOST_FRAME = 200


class Modems:
    def __init__(self, vehicles, send, frame=32, rate=100, range=1000):
        self.vehicles = [*vehicles]
        self.send = send
        self.frame = frame
        self.rate = rate
        self.range = range
        others = len(self.vehicles) - 1
        self.slot = (ANSWER_SECONDS + frame * 8 / rate
                     + others * (range / SPEED_OF_SOUND + SPARE_SECONDS))
        self.cores = {}
        self.ocean = None
        self.time = 0.0
        self.turn = 0
        self.asked = -math.inf
        self.sending = None
        self.heard = {}
        self.states = {}

    @property
    def turn_s(self):
        return self.slot * len(self.vehicles)

    @property
    def speaker(self):
        return self.vehicles[(self.turn - 1) % len(self.vehicles)]

    def greet(self, name, core):
        known, heard = self.cores.get(name, (core, 0.0))
        if known != core and self.time - heard < SILENCE_SECONDS:
            return f"another Core, at {known}, has the modem of {name}"
        self.cores[name] = core, self.time
        self.send(f"modem {self.frame} {self.turn_s:.3f}", core)
        return None

    def speak(self, name, core, turn, frame):
        if self.cores.get(name, (None,))[0] != core:
            return f"it speaks before it greets the modem of {name}"
        if len(frame) > self.frame:
            return f"{name} has a frame of {len(frame)} bytes, and its modem sends {self.frame}"
        if turn != self.turn or self.time - self.asked > ANSWER_SECONDS:
            return f"{name} answers its turn to speak too late, after more than {ANSWER_SECONDS} s"
        if name != self.speaker:
            return f"{name} speaks in the turn of {self.speaker}"
        if self.sending is not None:
            return f"{name} speaks twice in one turn"
        self.sending = self.carry(frame)
        return None

    def update(self, ocean, step, sensors, states):
        self.ocean = ocean
        self.time += step
        self.heard = {name: sensors[name].get(SENSOR) for name in self.vehicles}
        self.states = states
        turn = int(self.time / self.slot) + 1
        if turn != self.turn:
            self.turn = turn
            self.asked = self.time
            self.sending = None
            self.tell(self.speaker, f"turn {turn}")
        if self.sending:
            next(self.sending, None)

    def carry(self, frame):
        began = self.time
        while self.time < began + len(frame) * 8 / self.rate:
            yield
        message = f"{self.turn} {frame.hex()}"
        away = {name: self.distance(name) for name in self.vehicles if name != self.speaker}
        for name in sorted(away, key=away.get):
            if away[name] > self.range:
                break
            late = self.time + away[name] / SPEED_OF_SOUND + SPARE_SECONDS
            self.ocean.send_acoustic_message(self.vehicles.index(self.speaker),
                                             self.vehicles.index(name), "OWAY", message)
            yield
            while not (arrived := self.has_heard(name, message)) and self.time < late:
                yield
            if arrived:
                self.tell(name, f"heard {self.time - began:.3f} {frame.hex()}")

    def has_heard(self, name, message):
        return self.heard[name] is not None and self.heard[name][2] == message

    def distance(self, name):
        if name not in self.states or self.speaker not in self.states:
            return math.inf
        here, there = ((state.north, state.east, state.depth)
                       for state in (self.states[self.speaker], self.states[name]))
        return math.dist(here, there)

    def tell(self, name, text):
        if name in self.cores:
            self.send(text, self.cores[name][0])
