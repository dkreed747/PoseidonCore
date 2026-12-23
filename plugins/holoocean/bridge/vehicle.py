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
    """Where the vehicle is, in Poseidon's frame: metres, m/s, and radians clockwise from
    true north."""

    north: float
    east: float
    depth: float
    yaw: float
    v_north: float = 0.0
    v_east: float = 0.0
    v_down: float = 0.0
    yaw_rate: float = 0.0  # radians/s
    pitch: float = 0.0  # radians, nose up


@dataclass
class Setpoints:
    """What the Core wants. As made it is the stop: at the surface, the yaw held (NaN)."""

    yaw: float = math.nan
    speed: float = 0.0
    depth: float = 0.0
    payload: bool = False


STOP = Setpoints()


class Vehicle:
    """The platform without the autopilot. A subclass has the name of the HoloOcean agent it flies,
    and brings how that one moves."""

    MAX_SPEED: float  # m/s through the water
    MIN_SPEED: float  # m/s, the slowest it steers at. 0: it turns on the spot
    YAW_RATE: float  # radians/s that it always reaches at MIN_SPEED, to both sides, rounded down
    DAMPING: float  # N per m/s: what HoloOcean holds the vehicle back with
    DRAG: float  # N per (m/s)^2: the same
    SPEED_GAIN: float  # N of thrust per m/s too slow
    BUOYANCY = 0.0  # N, up, that the bridge adds to what HoloOcean's vehicle has: see felt()
    OFF: tuple  # the action that pushes nothing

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
        self.yaw = math.nan  # the vehicle's when one was last commanded, held while none is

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

        steered = math.isfinite(wanted.yaw)
        if steered or math.isnan(self.yaw):
            self.yaw = state.yaw
        speed = min(wanted.speed, self.MAX_SPEED) if math.isfinite(wanted.speed) else 0.0
        depth = wanted.depth if math.isfinite(wanted.depth) else 0.0
        aim = Setpoints(yaw=wanted.yaw if steered else self.yaw,
                        speed=max(speed, self.MIN_SPEED) if speed > 0 else 0.0,
                        depth=max(depth, SURFACE))

        ahead = ((state.v_north - self.current[0]) * math.cos(state.yaw)
                 + (state.v_east - self.current[1]) * math.sin(state.yaw))  # through the water
        watts = self.hotel_w + self.payload_w * self.payload + self.propulsion_w * aim.speed**3
        self.battery = max(0.0, self.battery - watts * step / 3600 / self.battery_wh)
        return self.drive(state, aim, ahead, step)

    def felt(self, state):
        """The current to ask HoloOcean for, [north, east, up], so that the vehicle feels its own,
        and its BUOYANCY.

        HoloOcean's current acts through DRAG only, and is lost beside its DAMPING toward
        standing still: a vehicle hardly drifts. This one pushes as hard as damping toward the
        moving water. The part that points up floats the vehicle, less and less as the hull comes
        out of the water."""
        velocity = (state.v_north, state.v_east)
        water = [flow - over_ground for flow, over_ground in zip(self.current, velocity)]
        through = self.DRAG * math.hypot(*water)
        push = [self.DAMPING * flow + through * each for flow, each in zip(self.current, water)]
        lift = self.BUOYANCY * min(1.0, max(0.0, state.depth - SURFACE))
        size = math.sqrt(self.DRAG * math.hypot(*push, lift))
        north, east = (over_ground + (each / size if size else 0.0)
                       for over_ground, each in zip(velocity, push))
        return north, east, lift / size - state.v_down if lift else 0.0


class HoveringAUV(Vehicle):
    """Eight thrusters. It can stop, and turn and dive on the spot."""

    MAX_SPEED = 2.0
    MIN_SPEED = 0.0
    YAW_RATE = 0.35  # it makes up to 0.42
    DAMPING = 31.0
    DRAG = 2.0
    OFF = (0.0,) * 8
    MAX_THRUST = 77.5  # N, each thruster. HoloOcean clamps there
    SPEED_GAIN = 150.0
    TURN_LIMIT = 0.35  # radians: a larger turn is made no harder than this one
    TURN_GAIN = 86.0  # N per radian still to turn
    TURN_DAMPING = 69.0  # N per radian/s already turning
    DIVE_GAIN = 0.5  # m/s per metre still to dive
    DIVE_RATE = 0.4  # m/s, the fastest dive or climb
    HEAVE_GAIN = 400.0  # N per m/s too slow in the dive

    def drive(self, state, aim, ahead, _step):
        turn = clamp(math.remainder(aim.yaw - state.yaw, math.tau), self.TURN_LIMIT)
        torque = self.TURN_GAIN * turn - self.TURN_DAMPING * state.yaw_rate
        dive = clamp(self.DIVE_GAIN * (aim.depth - state.depth), self.DIVE_RATE)
        return self.thrusters(self.surge(aim.speed, ahead), torque,
                              self.HEAVE_GAIN * (dive - state.v_down))

    def thrusters(self, surge, torque, heave):
        """Four up, then four level ones at 45 degrees, clockwise from the front right. Turning has
        priority over driving, so a fast vehicle still steers."""
        up = clamp(-heave / 4, self.MAX_THRUST)
        turn = clamp(torque, self.MAX_THRUST / 2)  # clockwise
        drive = clamp(surge / (4 * math.cos(math.pi / 4)), self.MAX_THRUST - abs(turn))
        return [up] * 4 + [drive - turn, drive + turn, drive + turn, drive - turn]


class TorpedoAUV(Vehicle):
    """One propeller and four fins, which steer only a vehicle that moves. So a speed above 0 is
    flown at MIN_SPEED at least. At speed 0 the propeller is off, and it holds neither yaw nor
    depth: it is a little lighter than water, and floats up until its mast is out. That is also how
    every failsafe surfaces it. To stay under water it must keep moving.

    Every number here is a guess that flies the stand-in of tests/bridge_test.py, until #169 has
    measured HoloOcean's."""

    MAX_SPEED = 2.0
    MIN_SPEED = 0.7
    YAW_RATE = 0.105
    DAMPING = 36.0
    DRAG = 2.0
    BUOYANCY = 6.0  # floats it up at about 0.15 m/s
    OFF = (0.0,) * 5
    MAX_THRUST = 100.0
    MAX_FIN = math.radians(25)  # HoloOcean takes 45 degrees
    SPEED_GAIN = 100.0
    TURN_GAIN = 1.5  # radians of rudder per radian still to turn
    TURN_DAMPING = 1.5  # radians of rudder per radian/s already turning
    PITCH_LIMIT = math.radians(20)  # the steepest dive or climb
    PITCH_PER_METRE = math.radians(10)  # of pitch per metre still to dive
    TRIM_RATE = math.radians(0.4)  # of pitch per second, per metre off: holds it against BUOYANCY
    TRIM_NEAR = 2.0  # metres off its depth, within which it trims
    TRIM_LIMIT = math.radians(15)
    PITCH_GAIN = 2.0  # radians of fin per radian of pitch
    PITCH_DAMPING = 1.5  # radians of fin per radian/s already pitching

    def __init__(self, *args, **settings):
        super().__init__(*args, **settings)
        self.pitch = math.nan  # a step ago
        self.trim = 0.0  # radians, nose up

    def drive(self, state, aim, ahead, step):
        pitching = (state.pitch - self.pitch) / step if math.isfinite(self.pitch) else 0.0
        self.pitch = state.pitch
        if aim.speed == 0:
            return list(self.OFF)
        turn = math.remainder(aim.yaw - state.yaw, math.tau)
        rudder = clamp(self.TURN_GAIN * turn - self.TURN_DAMPING * state.yaw_rate, self.MAX_FIN)
        climb = state.depth - aim.depth
        if abs(climb) < self.TRIM_NEAR:
            self.trim = clamp(self.trim + self.TRIM_RATE * climb * step, self.TRIM_LIMIT)
        nose = clamp(self.PITCH_PER_METRE * climb + self.trim, self.PITCH_LIMIT)
        up = clamp(self.PITCH_GAIN * (nose - state.pitch) - self.PITCH_DAMPING * pitching,
                   self.MAX_FIN)
        # Left, top, right, bottom. The signs are a guess too: positive fins lift the nose and
        # turn clockwise. HoloOcean takes them in degrees.
        fins = [math.degrees(each) for each in (up, rudder, up, rudder)]
        return [*fins, clamp(self.surge(aim.speed, ahead), self.MAX_THRUST)]


class SurfaceVessel(Vehicle):
    """Two propellers side by side at the stern, which turn it by pushing unequally, also on the
    spot. It has no depth to fly to, so it ignores the one commanded.

    Every number here is a guess that flies the stand-in of tests/bridge_test.py, until #169 has
    measured HoloOcean's. So is that a propeller also pushes backward: without that it cannot turn
    on the spot, and MIN_SPEED is not 0."""

    MAX_SPEED = 2.0
    MIN_SPEED = 0.0
    YAW_RATE = 0.17
    DAMPING = 200.0
    DRAG = 2.0
    OFF = (0.0,) * 2
    MAX_THRUST = 1000.0  # N, each propeller
    SPEED_GAIN = 400.0
    TURN_LIMIT = 0.52  # radians: a larger turn is made no harder than this one
    TURN_GAIN = 230.0  # N on each side per radian still to turn
    TURN_DAMPING = 200.0  # N on each side per radian/s already turning

    def drive(self, state, aim, ahead, _step):
        turn = clamp(math.remainder(aim.yaw - state.yaw, math.tau), self.TURN_LIMIT)
        # Clockwise. It has priority over driving, so a fast vessel still steers.
        side = clamp(self.TURN_GAIN * turn - self.TURN_DAMPING * state.yaw_rate, self.MAX_THRUST)
        drive = clamp(self.surge(aim.speed, ahead) / 2, self.MAX_THRUST - abs(side))
        return [drive + side, drive - side]  # left, right


KINDS = {kind.__name__: kind for kind in (HoveringAUV, TorpedoAUV, SurfaceVessel)}
