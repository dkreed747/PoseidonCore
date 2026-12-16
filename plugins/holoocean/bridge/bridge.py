"""Flies HoloOcean vehicles for Poseidon Cores, one Core to a vehicle. Runs where HoloOcean runs,
with HoloOcean's Python: bridge.py <world.json> [--headless]. See plugins/holoocean/README.md."""
import argparse
import json
import math
import socket

from vehicle import Setpoints, State, Vehicle, felt

TICKS = 30  # per second, of the world and of the autopilots


class Link:
    """The UDP side: setpoints in, the vehicle's state back to the Core that sent them."""

    def __init__(self, vehicles, port, host="127.0.0.1"):
        self.vehicles = vehicles
        self.cores = {}  # vehicle name: the address of the Core that drives it
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind((host, port))
        self.socket.setblocking(False)

    def receive(self):
        while True:
            try:
                datagram, core = self.socket.recvfrom(512)
            except BlockingIOError:
                return
            except ConnectionResetError:  # Windows: an earlier reply found its Core gone
                continue
            try:
                name, heading, speed, depth, payload = datagram.decode("ascii").split()
                vehicle = self.vehicles[name]
                setpoints = Setpoints(float(heading), float(speed), float(depth), payload == "1")
            except (ValueError, KeyError):
                print(f"refused from {core}: {datagram!r}", flush=True)
                continue
            # A vehicle follows one Core until that Core falls silent.
            if self.cores.get(name) != core:
                if not vehicle.silent:
                    continue
                print(f"{name} follows the Core at {core}", flush=True)
                self.cores[name] = core
            vehicle.command(setpoints)

    def send(self, name, state):
        if name in self.cores:
            vehicle = self.vehicles[name]
            text = (f"{state.north:.3f} {state.east:.3f} {state.depth:.3f} {round(state.heading, 2) % 360:.2f} "
                    f"{math.hypot(state.v_north, state.v_east):.3f} {vehicle.engaged:d} "
                    f"{vehicle.battery:.6f} {vehicle.payload:d} {state.depth < 1:d}")
            self.socket.sendto(text.encode("ascii"), self.cores[name])


def state_of(dynamics, origin):
    """HoloOcean's DynamicsSensor, north-west-up and counterclockwise, in Poseidon's frame."""
    vx, vy, vz, x, y, z = (float(each) for each in dynamics[3:9])
    return State(north=x - origin[0], east=origin[1] - y, depth=-z,
                 heading=-float(dynamics[17]) % 360, v_north=vx, v_east=-vy, v_down=-vz,
                 turn_rate=-math.degrees(float(dynamics[14])))


def scenario_of(world):
    """The HoloOcean scenario for a world file: a HoveringAUV per vehicle, on its thrusters."""
    origin = world["origin"]
    return {
        "name": "poseidon",
        "package_name": "Ocean",
        "world": world["world"],
        "main_agent": next(iter(world["vehicles"])),
        "ticks_per_sec": TICKS,
        "frames_per_sec": TICKS,  # no faster than real time: a Core ticks by the clock
        "agents": [
            {
                "agent_name": name,
                "agent_type": "HoveringAUV",
                "control_scheme": 0,
                "location": [origin[0] + vehicle["start"][0], origin[1] - vehicle["start"][1],
                             -vehicle["start"][2]],
                "rotation": [0, 0, -vehicle.get("heading", 0)],
                "sensors": [{"sensor_type": "DynamicsSensor"}],
            }
            for name, vehicle in world["vehicles"].items()
        ],
    }


def run(env, world, link):
    """Steps the world for ever: one tick of every vehicle's platform, then one of the ocean."""
    vehicles = link.vehicles
    full = env.tick()
    while True:
        link.receive()
        for name, vehicle in vehicles.items():
            # With a single vehicle HoloOcean returns its sensors without its name.
            sensors = full[name] if len(vehicles) > 1 else full
            state = state_of(sensors["DynamicsSensor"], world["origin"])
            env.act(name, vehicle.update(state, 1 / TICKS))
            north, east = felt(vehicle.current, [state.v_north, state.v_east])
            env.set_ocean_currents(name, [north, -east, 0])
            link.send(name, state)
        full = env.tick()


def vehicles_of(world):
    """The platform of each vehicle in a world file. Anything else there is refused."""
    return {
        name: Vehicle(world.get("current", (0, 0)),
                      **{key: value for key, value in settings.items()
                         if key not in ("start", "heading")})
        for name, settings in world["vehicles"].items()
    }


def main():
    import holoocean  # here, so that the rest runs where HoloOcean is not installed

    parser = argparse.ArgumentParser(description="Flies HoloOcean vehicles for Poseidon Cores.")
    parser.add_argument("world", help="the world file")
    parser.add_argument("--headless", action="store_true", help="open no window")
    options = parser.parse_args()
    with open(options.world, encoding="utf-8") as file:
        world = json.load(file)
    link = Link(vehicles_of(world), world["port"])
    with holoocean.make(scenario_cfg=scenario_of(world),
                        show_viewport=not options.headless) as env:
        print(f"{', '.join(link.vehicles)} in {world['world']}, port {world['port']}", flush=True)
        run(env, world, link)


if __name__ == "__main__":
    main()
