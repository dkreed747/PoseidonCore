"""The platform of one HoloOcean vehicle: what sits between Poseidon's setpoints and the vehicle's
thrusters and fins. It calls neither HoloOcean nor the network, so a test can fly it."""
import math
import time
from dataclasses import dataclass

SILENCE = 1.0  # seconds without a word from the Core before the platform stops and surfaces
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
    pitch: float = 0.0  # nose up


@dataclass
class Setpoints:
    """What the Core wants. As made it is the stop: at the surface, the heading held (NaN)."""

    heading: float = math.nan
    speed: float = 0.0
    depth: float = 0.0
    payload: bool = False


STOP = Setpoints()


class Vehicle:
    """The platform without the autopilot. A subclass has the name of the HoloOcean agent it flies,
    and brings how that one moves."""

    MAX_SPEED: float  # m/s through the water
    MIN_SPEED: float  # m/s, the slowest it steers at. 0: it turns on the spot
    TURN_RATE: float  # degrees/s that it always reaches at MIN_SPEED, to both sides, rounded down
    DAMPING: float  # N per m/s: what HoloOcean holds the vehicle back with
    DRAG: float  # N per (m/s)^2: the same
    SPEED_GAIN: float  # N of thrust per m/s too slow
    OFF: tuple  # the action that pushes nothing

    def pace(self, aim, _depth):
        """The speed to fly toward `aim`, Setpoints made good, at the depth where the vehicle is."""
        return aim.speed

    def drive(self, state, aim, ahead, step):
        """HoloOcean's action toward `aim`, from `ahead`, the speed through the water now."""
        raise NotImplementedError

    def surge(self, speed, ahead):
        """The thrust, N, that keeps `speed` and makes up what `ahead` lacks of it. None at speed 0:
        the vehicle drifts with the water."""
        return (0.0 if speed == 0 else self.DAMPING * speed + self.DRAG * speed**2
                + self.SPEED_GAIN * (speed - ahead))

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
        """Advances the platform by `step` seconds and returns HoloOcean's action."""
        # The platform's last word. The platform stop or a flat battery ends it for good.
        self.engaged = self.engaged and self.battery > 0 and not self.stopped
        wanted = self.setpoints if self.engaged and not self.silent else STOP
        self.payload = wanted.payload
        self.connected = state.depth < RADIO_DEPTH

        steered = math.isfinite(wanted.heading)
        if steered or math.isnan(self.heading):
            self.heading = state.heading
        speed = wanted.speed if math.isfinite(wanted.speed) else 0.0
        depth = wanted.depth if math.isfinite(wanted.depth) else 0.0
        aim = Setpoints(heading=wanted.heading if steered else self.heading,
                        speed=min(max(0.0, speed), self.MAX_SPEED), depth=max(depth, SURFACE))
        aim.speed = self.pace(aim, state.depth)

        heading = math.radians(state.heading)
        ahead = ((state.v_north - self.current[0]) * math.cos(heading)
                 + (state.v_east - self.current[1]) * math.sin(heading))  # through the water
        watts = self.hotel_w + self.payload_w * self.payload + self.propulsion_w * aim.speed**3
        self.battery = max(0.0, self.battery - watts * step / 3600 / self.battery_wh)
        return self.drive(state, aim, ahead, step)

    def felt(self, velocity):
        """The current to ask HoloOcean for, [north, east], so that the vehicle feels its own.

        HoloOcean's current acts through DRAG only, and is lost beside its DAMPING toward
        standing still: a vehicle hardly drifts. This one pushes as hard as damping toward the
        moving water."""
        water = [flow - over_ground for flow, over_ground in zip(self.current, velocity)]
        through = self.DRAG * math.hypot(*water)
        push = [self.DAMPING * flow + through * each for flow, each in zip(self.current, water)]
        size = math.sqrt(self.DRAG * math.hypot(*push))
        return [over_ground + (each / size if size else 0.0)
                for over_ground, each in zip(velocity, push)]


class HoveringAUV(Vehicle):
    """Eight thrusters. It can stop, and turn and dive on the spot."""

    MAX_SPEED = 2.0
    MIN_SPEED = 0.0
    TURN_RATE = 20.0  # it makes up to 24
    DAMPING = 31.0
    DRAG = 2.0
    OFF = (0.0,) * 8
    MAX_THRUST = 77.5  # N, each thruster. HoloOcean clamps there
    SPEED_GAIN = 150.0
    TURN_LIMIT = 20.0  # degrees: a larger turn is made no harder than this one
    TURN_GAIN = 1.5  # N per degree still to turn
    TURN_DAMPING = 1.2  # N per degree/s already turning
    DIVE_GAIN = 0.5  # m/s per metre still to dive
    DIVE_RATE = 0.4  # m/s, the fastest dive or climb
    HEAVE_GAIN = 400.0  # N per m/s too slow in the dive

    def drive(self, state, aim, ahead, _step):
        turn = clamp(math.remainder(aim.heading - state.heading, 360), self.TURN_LIMIT)
        yaw = self.TURN_GAIN * turn - self.TURN_DAMPING * state.turn_rate
        dive = clamp(self.DIVE_GAIN * (aim.depth - state.depth), self.DIVE_RATE)
        return self.thrusters(self.surge(aim.speed, ahead), yaw,
                              self.HEAVE_GAIN * (dive - state.v_down))

    def thrusters(self, surge, yaw, heave):
        """Four up, then four level ones at 45 degrees, clockwise from the front right. Turning has
        priority over driving, so a fast vehicle still steers."""
        up = clamp(-heave / 4, self.MAX_THRUST)
        turn = clamp(yaw, self.MAX_THRUST / 2)  # clockwise
        drive = clamp(surge / (4 * math.cos(math.pi / 4)), self.MAX_THRUST - abs(turn))
        return [up] * 4 + [drive - turn, drive + turn, drive + turn, drive - turn]


class TorpedoAUV(Vehicle):
    """One propeller and four fins, which steer only a vehicle that moves. So a speed above 0 is
    flown at MIN_SPEED at least. At speed 0 the propeller is off, and it holds neither heading nor
    depth. Stopped at the surface, which is also what every failsafe asks for, it drives up first:
    nothing says that it floats up by itself.

    Every number here is a guess that flies the stand-in of tests/bridge_test.py, until #169 has
    measured HoloOcean's."""

    MAX_SPEED = 2.0
    MIN_SPEED = 0.7
    TURN_RATE = 6.0
    DAMPING = 36.0
    DRAG = 2.0
    OFF = (0.0,) * 5
    MAX_THRUST = 100.0
    MAX_FIN = 25.0  # degrees. HoloOcean takes 45
    SPEED_GAIN = 100.0
    TURN_GAIN = 1.5  # degrees of rudder per degree still to turn
    TURN_DAMPING = 1.5  # degrees of rudder per degree/s already turning
    PITCH_LIMIT = 20.0  # degrees, the steepest dive or climb
    PITCH_PER_METRE = 6.0  # degrees of pitch per metre still to dive
    PITCH_GAIN = 2.0  # degrees of fin per degree of pitch
    PITCH_DAMPING = 1.5  # degrees of fin per degree/s already pitching

    def __init__(self, *args, **settings):
        super().__init__(*args, **settings)
        self.surfacing = False
        self.pitch = math.nan  # a step ago

    def pace(self, aim, depth):
        # From below the radio's reach until well inside it, so that it does not start and stop.
        reached = (RADIO_DEPTH + SURFACE) / 2 if self.surfacing else RADIO_DEPTH
        self.surfacing = aim.speed == 0 and aim.depth < RADIO_DEPTH and depth >= reached
        return max(aim.speed, self.MIN_SPEED) if aim.speed > 0 or self.surfacing else 0.0

    def drive(self, state, aim, ahead, step):
        pitching = (state.pitch - self.pitch) / step if math.isfinite(self.pitch) else 0.0
        self.pitch = state.pitch
        if aim.speed == 0:
            return list(self.OFF)
        turn = math.remainder(aim.heading - state.heading, 360)
        yaw = clamp(self.TURN_GAIN * turn - self.TURN_DAMPING * state.turn_rate, self.MAX_FIN)
        nose = clamp(self.PITCH_PER_METRE * (state.depth - aim.depth),
                     self.PITCH_LIMIT)
        up = clamp(self.PITCH_GAIN * (nose - state.pitch) - self.PITCH_DAMPING * pitching,
                   self.MAX_FIN)
        # Left, top, right, bottom. The signs are a guess too: positive fins lift the nose and
        # turn clockwise.
        return [up, yaw, up, yaw, clamp(self.surge(aim.speed, ahead), self.MAX_THRUST)]


class SurfaceVessel(Vehicle):
    """Two propellers side by side at the stern, which turn it by pushing unequally, also on the
    spot. It has no depth to fly to, so it ignores the one commanded.

    Every number here is a guess that flies the stand-in of tests/bridge_test.py, until #169 has
    measured HoloOcean's. So is that a propeller also pushes backward: without that it cannot turn
    on the spot, and MIN_SPEED is not 0."""

    MAX_SPEED = 2.0
    MIN_SPEED = 0.0
    TURN_RATE = 10.0
    DAMPING = 200.0
    DRAG = 2.0
    OFF = (0.0,) * 2
    MAX_THRUST = 1000.0  # N, each propeller
    SPEED_GAIN = 400.0
    TURN_LIMIT = 30.0  # degrees: a larger turn is made no harder than this one
    TURN_GAIN = 4.0  # N on each side per degree still to turn
    TURN_DAMPING = 3.5  # N on each side per degree/s already turning

    def drive(self, state, aim, ahead, _step):
        turn = clamp(math.remainder(aim.heading - state.heading, 360), self.TURN_LIMIT)
        # Clockwise. It has priority over driving, so a fast vessel still steers.
        yaw = clamp(self.TURN_GAIN * turn - self.TURN_DAMPING * state.turn_rate, self.MAX_THRUST)
        drive = clamp(self.surge(aim.speed, ahead) / 2, self.MAX_THRUST - abs(yaw))
        return [drive + yaw, drive - yaw]  # left, right


KINDS = {kind.__name__: kind for kind in (HoveringAUV, TorpedoAUV, SurfaceVessel)}
