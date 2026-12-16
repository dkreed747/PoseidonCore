"""The platform of one HoloOcean HoveringAUV: what sits between Poseidon's setpoints and the
vehicle's eight thrusters. It knows nothing of HoloOcean or the network, so a test can fly it."""
import math
from dataclasses import dataclass

MAX_THRUST = 77.5  # N, each thruster. HoloOcean clamps there
SILENCE = 1.0  # seconds without a word from the Core before the platform stops and surfaces
MAX_SPEED = 2.0  # m/s through the water
DAMPING = 31.0  # N per m/s: what HoloOcean holds a HoveringAUV back with
DRAG = 2.0  # N per (m/s)^2: the same
SPEED_GAIN = 150.0  # N of thrust per m/s too slow
TURN_LIMIT = 20.0  # degrees: a larger turn is made no harder than this one
TURN_GAIN = 1.5  # N per degree still to turn
TURN_DAMPING = 1.2  # N per degree/s already turning
DIVE_GAIN = 0.5  # m/s per metre still to dive
DIVE_RATE = 0.4  # m/s, the fastest dive or climb
HEAVE_GAIN = 400.0  # N per m/s too slow in the dive
BATTERY = 500.0 * 3600  # J
HOTEL, PAYLOAD = 20.0, 30.0  # W: drawn all the time, and while the payload is on
PROPULSION = 100.0  # W at 1 m/s, grows with speed cubed
RADIO_DEPTH = 1.0  # metres: the antenna is out of the water above it
SURFACE = 0.4  # metres: the shallowest the autopilot goes. Out of the water the thrusters are cut


def clamp(value, most):
    return max(-most, min(most, value))


@dataclass
class State:
    """Where the vehicle is, in Poseidon's frame: metres, degrees true, m/s, degrees/s."""

    north: float
    east: float
    depth: float
    heading: float
    v_north: float = 0.0
    v_east: float = 0.0
    v_down: float = 0.0
    turn_rate: float = 0.0  # clockwise


@dataclass
class Setpoints:
    """What the Core wants. NaN is not commanded: the platform holds what it has."""

    heading: float = math.nan
    speed: float = math.nan
    depth: float = math.nan
    payload: bool = False


STOP = Setpoints(speed=0.0, depth=0.0)


class Vehicle:
    def __init__(self, battery=1.0):
        self.battery = battery  # charge left, 0 to 1
        self.engaged = True  # following the setpoints
        self.payload = False
        self.connected = False  # the radio reaches an operator
        self.time = 0.0
        self.heard = -math.inf  # when the Core last spoke
        self.setpoints = STOP
        self.heading = self.depth = math.nan  # held while none is commanded

    @property
    def silent(self):
        """No Core has spoken for a while."""
        return self.time - self.heard >= SILENCE

    def command(self, setpoints):
        self.setpoints = setpoints
        self.heard = self.time

    def update(self, state, step):
        """Advances the platform by `step` seconds and returns the thrusters' forces."""
        self.time += step
        # The platform's last word. A flat battery ends it for good.
        self.engaged = self.engaged and self.battery > 0
        wanted = self.setpoints if self.engaged and not self.silent else STOP
        self.payload = wanted.payload
        self.connected = state.depth < RADIO_DEPTH

        self.heading = next(filter(math.isfinite, (wanted.heading, self.heading, state.heading)))
        self.depth = next(filter(math.isfinite, (wanted.depth, self.depth, state.depth)))
        speed = min(max(0.0, wanted.speed), MAX_SPEED) if math.isfinite(wanted.speed) else 0.0

        heading = math.radians(state.heading)
        ahead = state.v_north * math.cos(heading) + state.v_east * math.sin(heading)
        # Stopped, the thrusters are off and the vehicle drifts with the water.
        surge = (0.0 if speed == 0 else
                 DAMPING * speed + DRAG * speed**2 + SPEED_GAIN * (speed - ahead))
        turn = clamp(math.remainder(self.heading - state.heading, 360), TURN_LIMIT)
        yaw = TURN_GAIN * turn - TURN_DAMPING * state.turn_rate
        dive = clamp(DIVE_GAIN * (max(self.depth, SURFACE) - state.depth), DIVE_RATE)
        heave = HEAVE_GAIN * (dive - state.v_down)

        watts = HOTEL + PAYLOAD * self.payload + PROPULSION * speed**3
        self.battery = max(0.0, self.battery - watts * step / BATTERY)
        return thrusters(surge, yaw, heave)


def thrusters(surge, yaw, heave):
    """HoloOcean's eight forces: four up, then four level ones at 45 degrees, clockwise from the
    front right. Turning has priority over driving, so a fast vehicle still steers."""
    up = clamp(-heave / 4, MAX_THRUST)
    turn = clamp(yaw, MAX_THRUST / 2)  # clockwise
    drive = clamp(surge / (4 * math.cos(math.pi / 4)), MAX_THRUST - abs(turn))
    return [up] * 4 + [drive - turn, drive + turn, drive + turn, drive - turn]
