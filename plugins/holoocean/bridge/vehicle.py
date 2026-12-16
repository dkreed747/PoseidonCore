"""The platform of one HoloOcean HoveringAUV: what sits between Poseidon's setpoints and the
vehicle's eight thrusters. It knows nothing of HoloOcean or the network, so a test can fly it."""
import math
from dataclasses import dataclass

MAX_THRUST = 77.5  # N, each thruster. HoloOcean clamps there
SILENCE = 1.0  # seconds without a word from the Core before the platform stops and surfaces
MAX_SPEED = 2.0  # m/s through the water
DAMPING = 31.0  # N per m/s. HoloOcean damps a HoveringAUV's speed over the ground
DRAG = 2.0  # N per (m/s)^2, through the water, as HoloOcean applies it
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
    def __init__(self, current=(0.0, 0.0), battery=1.0, battery_wh=500.0, hotel_w=20.0,
                 payload_w=30.0, propulsion_w=100.0, stop_at=math.inf):
        self.current = current  # [north, east], m/s
        self.battery = battery  # 0 to 1
        self.battery_wh = battery_wh
        self.hotel_w = hotel_w  # drawn all the time
        self.payload_w = payload_w  # drawn while the payload is on
        self.propulsion_w = propulsion_w  # drawn at 1 m/s, grows with speed cubed
        self.stop_at = stop_at  # seconds: when the operator stops the vehicle
        self.engaged = True  # following the setpoints
        self.payload = False
        self.time = 0.0
        self.heard = -math.inf  # when the Core last spoke
        self.setpoints = STOP
        self.hold_heading = None
        self.hold_depth = None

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
        # The platform's last word. A flat battery or the operator's stop ends it for good.
        self.engaged = self.engaged and self.battery > 0 and self.time < self.stop_at
        wanted = self.setpoints if self.engaged and not self.silent else STOP
        self.payload = wanted.payload

        if self.hold_heading is None or math.isfinite(wanted.heading):
            self.hold_heading = wanted.heading if math.isfinite(wanted.heading) else state.heading
        if self.hold_depth is None or math.isfinite(wanted.depth):
            self.hold_depth = wanted.depth if math.isfinite(wanted.depth) else state.depth
        speed = min(max(0.0, wanted.speed), MAX_SPEED) if math.isfinite(wanted.speed) else 0.0

        heading = math.radians(state.heading)
        through_water = ((state.v_north - self.current[0]) * math.cos(heading)
                         + (state.v_east - self.current[1]) * math.sin(heading))
        # Stopped, the thrusters are off and the vehicle drifts with the water.
        surge = (0.0 if speed == 0 else
                 DAMPING * speed + DRAG * speed**2 + 150 * (speed - through_water))
        turn = clamp(math.remainder(self.hold_heading - state.heading, 360), 20)
        yaw = 1.5 * turn - 1.2 * state.turn_rate
        dive = clamp(0.5 * (max(self.hold_depth, SURFACE) - state.depth), 0.4)
        heave = 400 * (dive - state.v_down)

        watts = self.hotel_w + self.payload_w * self.payload + self.propulsion_w * speed**3
        self.battery = max(0.0, self.battery - watts * step / 3600 / self.battery_wh)
        return thrusters(surge, yaw, heave)


def felt(current, velocity):
    """The current to ask HoloOcean for, [north, east], so that the vehicle feels `current`.

    HoloOcean's current only acts through DRAG, which is far weaker than its DAMPING toward
    standing still, so a vehicle hardly drifts. This is the current whose push is the one that
    damping toward the moving water would give."""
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
