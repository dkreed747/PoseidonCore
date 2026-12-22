"""The platform of one HoloOcean HoveringAUV: what sits between Poseidon's setpoints and the
vehicle's eight thrusters. It calls neither HoloOcean nor the network, so a test can fly it."""
import math
import time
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
    """What the Core wants. As made it is the stop: at the surface, the heading held (NaN)."""

    heading: float = math.nan
    speed: float = 0.0
    depth: float = 0.0
    payload: bool = False


STOP = Setpoints()


class Vehicle:
    def __init__(self, current=(0.0, 0.0), battery=1.0, battery_wh=500.0, hotel_w=20.0,
                 payload_w=30.0, propulsion_w=100.0):
        self.battery = battery  # charge left, 0 to 1
        self.battery_wh = battery_wh  # capacity
        self.hotel_w = hotel_w  # drawn all the time
        self.payload_w = payload_w  # drawn while the payload is on
        self.propulsion_w = propulsion_w  # drawn at 1 m/s, grows with speed cubed
        self.current = current  # of the water, [north, east], m/s
        self.stopped = False  # at the platform, by the operator
        self.engaged = True  # following the setpoints
        self.payload = False
        self.connected = False  # the radio reaches an operator
        self.clock = time.monotonic  # not the world's: that may run slower than the Core
        self.heard = -math.inf  # when the Core last spoke
        self.setpoints = STOP
        self.heading = math.nan  # the vehicle's when one was last commanded, held while none is

    @property
    def silent(self):
        """No Core has spoken for a while."""
        return self.clock() - self.heard >= SILENCE

    def stop(self):
        """The platform stop: nothing a Core says moves the vehicle again."""
        self.stopped = True

    def command(self, setpoints):
        self.setpoints = setpoints
        self.heard = self.clock()

    def update(self, state, step):
        """Advances the platform by `step` seconds and returns the thrusters' forces."""
        # The platform's last word. The platform stop or a flat battery ends it for good.
        self.engaged = self.engaged and self.battery > 0 and not self.stopped
        wanted = self.setpoints if self.engaged and not self.silent else STOP
        self.payload = wanted.payload
        self.connected = state.depth < RADIO_DEPTH

        steered = math.isfinite(wanted.heading)
        if steered or math.isnan(self.heading):
            self.heading = state.heading
        heading_to = wanted.heading if steered else self.heading
        depth = wanted.depth if math.isfinite(wanted.depth) else 0.0
        speed = min(max(0.0, wanted.speed), MAX_SPEED) if math.isfinite(wanted.speed) else 0.0

        heading = math.radians(state.heading)
        ahead = ((state.v_north - self.current[0]) * math.cos(heading)
                 + (state.v_east - self.current[1]) * math.sin(heading))  # through the water
        # Stopped, the thrusters are off and the vehicle drifts with the water.
        surge = (0.0 if speed == 0 else
                 DAMPING * speed + DRAG * speed**2 + SPEED_GAIN * (speed - ahead))
        turn = clamp(math.remainder(heading_to - state.heading, 360), TURN_LIMIT)
        yaw = TURN_GAIN * turn - TURN_DAMPING * state.turn_rate
        dive = clamp(DIVE_GAIN * (max(depth, SURFACE) - state.depth), DIVE_RATE)
        heave = HEAVE_GAIN * (dive - state.v_down)

        watts = self.hotel_w + self.payload_w * self.payload + self.propulsion_w * speed**3
        self.battery = max(0.0, self.battery - watts * step / 3600 / self.battery_wh)
        return thrusters(surge, yaw, heave)


def felt(current, velocity):
    """The current to ask HoloOcean for, [north, east], so that the vehicle feels `current`.

    HoloOcean's current acts through DRAG only, and is lost beside its DAMPING toward standing
    still: a vehicle hardly drifts. This one pushes as hard as damping toward the moving water."""
    water = [flow - over_ground for flow, over_ground in zip(current, velocity)]
    through = DRAG * math.hypot(*water)
    push = [DAMPING * flow + through * each for flow, each in zip(current, water)]
    size = math.sqrt(DRAG * math.hypot(*push))
    return [over_ground + (each / size if size else 0.0)
            for over_ground, each in zip(velocity, push)]


def thrusters(surge, yaw, heave):
    """HoloOcean's eight forces: four up, then four level ones at 45 degrees, clockwise from the
    front right. Turning has priority over driving, so a fast vehicle still steers."""
    up = clamp(-heave / 4, MAX_THRUST)
    turn = clamp(yaw, MAX_THRUST / 2)  # clockwise
    drive = clamp(surge / (4 * math.cos(math.pi / 4)), MAX_THRUST - abs(turn))
    return [up] * 4 + [drive - turn, drive + turn, drive + turn, drive - turn]
