# HoloOcean adapter

Flies a [HoloOcean](https://github.com/byu-holoocean/HoloOcean) vehicle with the same missions as
the simulator and the hardware. HoloOcean is driven from Python on a machine with a GPU, and the
Core is C++ in a container. So the adapter is two halves with UDP between them.

```mermaid
flowchart LR
  c0["Container: a Core<br/>Io holoocean, vehicle auv1"] <-->|"setpoints / telemetry"| p0
  c1["Container: a second Core<br/>vehicle usv1"] <--> p1
  subgraph host["bridge.py, on the machine with the GPU"]
    p0["Platform of auv1<br/>autopilot, battery, payload"] <-->|"thrusters / sensors"| ocean["HoloOcean<br/>one world"]
    p1["Platform of usv1"] <--> ocean
  end
```

![The demo mission in the built-in simulator and in HoloOcean](../../docs/demo-holoocean.png)

## Fly it

On Windows with Docker Desktop, from the repository root in Git Bash. Linux is not supported yet:
`host.docker.internal` does not resolve there, and the bridge listens on loopback only (#67).

| Step | Command |
| --- | --- |
| 1. Install HoloOcean 2.4.1 and its `Ocean` package, by its own instructions | |
| 2. Start the world, with HoloOcean's Python. `--headless` opens no window | `python plugins/holoocean/bridge/bridge.py plugins/holoocean/bridge/world.json` |
| 3. Build the plugins in the Poseidon Plugins container, which VS Code opens from `.devcontainer/plugin`, and mount it | `cmake -S plugins/holoocean -B build/holoocean -G Ninja && cmake --build build/holoocean && cp build/holoocean/*.so deploy/plugins/ && cp build/holoocean/surface/*.so deploy/surface/` |
| 4. Put the demo missions and their subtrees in the tree library. Each Core says that it does not save the one for the other kind of vehicle | `cp demo/mission.yaml demo/surface.yaml demo/trees/*.yaml deploy/trees/` |
| 5. Serve a Core on it | `PLATFORM=holoocean.yaml docker compose -f deploy/compose.yaml up --build` |
| 6. Fly the demo, about 13 minutes | `docker compose -f deploy/compose.yaml run --rm poseidon take`, then the same with `start demo --watch` |

For a surface vessel, give step 2 `surface.json` in place of `world.json`, step 5
`PLATFORM=holoocean-surface.yaml`, and step 6 `start surface-demo --watch`.

For a torpedo and a surface vessel in one world, give step 2 `two.json`, and step 5
`PLATFORM=holoocean.yaml SECOND=holoocean-surface.yaml docker compose -f deploy/compose.yaml --profile team up --build`.
Commands then reach both with `CLIENT=team.json5` in front, and name a Core:
`poseidon --core usv1 take`, then `poseidon --core usv1 start surface-demo`. Stop both with
`--profile team down`: a plain `down` leaves the second one flying.

Nothing keeps the two apart, and both demos drift at the same place, where the torpedo floats up. So
start `demo` on `auv1` first, and `surface-demo` on `usv1` six minutes later, when the torpedo has left.

For a torpedo, give step 2 `torpedo.json` in place of `world.json`. The other steps are the same. The
demo then looks different, because its areas are tight for a vehicle that needs 10 m to turn:

- The drift at 5 m goes far outside its 10 m area: 30 m from the center in HoloOcean, and up to 37 m on the
  stand-in ocean.
  Its propeller stops, it floats up, and it drives down and back in a wide turn.
- The loiter flies 13 to 20 m from its center and not 12, in HoloOcean after one wide loop out to 31 m, and reports one fault: `the vehicle cannot turn
  tight enough for this circle in this current: make it wider`.

For a target to look for, add it to any of these world files, and a `detector_range` to each vehicle that
is to see it:

```json
{
  "world": "OpenWater", "port": 7500, "origin": [0, 0], "current": [-0.1, 0.25],
  "vehicles": { "auv1": { "start": [0, 0, 1], "yaw": 0, "detector_range": 50 } },
  "target": { "center": [100, 0], "radius": 60, "speed": 0.5, "seed": 1 }
}
```

The target is a surface vessel that no Core drives, and the bridge's `stop` does not stop it. To see what
the Core reports, use `watch detector.contact` where step 6 has `take`. It shows `?` while no target is in
range. A Core reports a contact only with a `geo_origin` in its platform file:
`deploy/config/holoocean.yaml` and `holoocean-surface.yaml` have one, the same in both.

With `--fly <command>` at the end of step 2, the bridge runs that command once the world is open, closes the world
when it ends, and exits as it did.

To record the flight, add `--track <file.csv>` in step 2: every vehicle's position once a second, and
the target's. It does not say which behavior ran, so `demo/plot.py` cannot draw it.

If nothing moves, the Core's output says what it misses, and the bridge's whom it refused and why.

Serve the Core, as in step 5: `poseidon-core <mission> <track>` does not run by the clock.

### Robots that talk by sound

Add a `modem` to the world file, and every vehicle in it has a sound modem:

```json
"modem": { "frame": 32, "rate": 100, "range": 1000 }
```

Then add a link to the platform file of each Core. For the two vehicles of `two.json`, at the end of
`deploy/config/holoocean.yaml`:

```yaml
links:
  sound: { type: holoocean, vehicle: auv1 }
```

and of `deploy/config/holoocean-surface.yaml`:

```yaml
links:
  sound: { type: holoocean, vehicle: usv1 }
```

`vehicle` is the one that this Core drives, as in its `holoocean` entry. `host` and `port` are optional, with the
defaults of that entry. Each Core also needs a `number` of its own and a `state` folder. The two files have both.

The Core says `link sound: hears robot 2` when it works. No mission changes: see "Links to other robots" in
`docs/platform.md`.

| Setting | Default | |
| --- | --- | --- |
| `frame` | 32 | The largest frame, bytes, 32 to 200: what a datagram of 512 bytes holds in hexadecimal |
| `rate` | 100 | bit/s, at least 1. A frame takes as long as its bytes need |
| `range` | 1000 | Metres, depth counted. Farther away nobody hears it |

- **The vehicles take turns,** in the order of the world file, so no two speak at once: HoloOcean loses both
  then (#169). Each keeps its turn, also with nothing to say or without a Core. With the defaults two
  vehicles each speak every 7 s, three every 13 s and four every 20 s. A smaller `range` or a higher
  `rate` makes that shorter. The bridge says at its start how long it is.
- **A frame of 32 bytes carries whom a robot hears, a position or a contact, but no name or role yet** (#171), and a
  mission finds another robot by its role. To fly a mission that reads another robot, give it `"frame": 200`,
  and a `rate` to go with it: at 5400 three vehicles each speak every 6 s.
- The sound is HoloOcean's, from its `AcousticBeaconSensor`, and takes its time on the way. A frame goes to the
  vehicles in range one after the other, the nearest first, so the last of them hears it a little later
  than real sound would arrive (#586).
- **The world must run at real time,** or nearly. The turns go by the world's time, and a Core counts them by the
  clock: in a world below about a third of real time the Cores lose and find each other again and again.
- The target has no modem.

This has run only on the tests' stand-in ocean, whose beacons delay and lose messages as HoloOcean's were
measured to (#169).

### Scout and tag

Two surface vessels search for a wandering target, and a torpedo goes after their reports and tags it: the
[demo](../../README.md#scout-and-tag) of the simulator with the same missions, in one HoloOcean world. After steps 1
and 3 above, with HoloOcean's Python on the `PATH` or named by `PYTHON`:

```sh
demo/scout-and-tag/holoocean/fly.sh
```

It builds the demo's image, opens the world, flies a Core for each vehicle, and closes the world when the chaser is
home, after two to four minutes. The picture is `demo/out/scout-and-tag/track.png`. Type `stop` there to stop the
vehicles. That ends the flight, so the world closes too. The three Cores run in one container, and share values over
the simulator's fast link.

Nothing keeps the vehicles apart. Both scouts may follow the target at once, and on the stand-in ocean they then
came within 2 m of each other in 5 of 16 flights (#587). This has not flown in HoloOcean yet.

## Settings

The Io's are in the platform file, all optional: `vehicle`, the one this Core drives (`auv1`),
the bridge's `host` (`host.docker.internal`, the machine outside the container) and UDP
`port` (7500), and `geo_origin`, where on the Earth the world's zero is, such as
`{ latitude: 43.07, longitude: -70.71 }`. Without it there is no `nav.geo_position`, and no
`detector.contact`: the Core says so when a target comes in range. Give every Core
in one world the same one.

A vehicle that counts its positions from a zero of its own, such as where it starts, has a `local_origin`: that zero in
the world, such as `{ north: 51, east: -45 }`. `nav.position` is then metres from there. Without it the vehicle's local
frame has the world's zero.

The world's are in the bridge's JSON file. Positions there are lists, `[north, east, depth]`: the bridge is Python and reads no Forge type.

| Setting | |
| --- | --- |
| `world` | A world of HoloOcean's `Ocean` package, such as `OpenWater` |
| `port` | The UDP port. The bridge listens on this machine only |
| `origin` | HoloOcean's `[x, y]` of the world's zero, which positions here are counted from. HoloOcean's x is north |
| `current` | The water's, `[north, east]` in m/s, at most what each `kind` takes, below. Optional, none by default. The demo's is set |
| `vehicles` | By name: `start`, on the surface for a `SurfaceVessel`, and if you like `kind`, below, `yaw`, radians clockwise from true north, `detector_range`, and the battery's settings below |
| `modem` | A sound modem for every vehicle, [above](#robots-that-talk-by-sound). Optional. Needs two vehicles |
| `target` | A vessel that wanders, below. Optional. Needs a vehicle with a `detector_range` |

| `kind` | Can | Cannot |
| --- | --- | --- |
| `HoveringAUV`, the default | Stop, and turn and dive on the spot. At most 2 m/s, in a current of at most 2 m/s | |
| `TorpedoAUV` | Fly between 1 and 3 m/s, and turn at 0.1 radians/s, a circle of 10 m at its slowest, in a current of at most 0.4 m/s. In a stronger one it lost its depth on the stand-in ocean. A lower speed above 0 is flown at 1 | Stop and hold. At speed 0 its propeller is off: it floats up at about 0.15 m/s until its mast is out, drifts, and does not steer. To stay under water it must keep moving. A turn against the current is slower: 0.045 radians/s at 1 m/s in the demo's current, on the stand-in ocean. In that current `Loiter` asks for a `radius` of 17 m or more |
| `SurfaceVessel` | Stop, and turn on the spot at 0.2 radians/s. At most 3 m/s, in a current of at most 0.7 m/s | Dive. Its Core loads the surface plugins: `core: { plugins: surface }` |

`torpedo.json` is `world.json` with a torpedo. It has flown the demo in HoloOcean 2.4.1 to its end, in 746 s.
`surface.json` has a surface vessel, `usv1`. It has flown only on the tests' stand-in ocean, which moves as
HoloOcean's vehicles were measured to (#169).

A vehicle with a `detector_range`, in metres, reports the `target` while it is nearer than that, over the
ground and at any depth: where it is, its course and its speed, without noise. Without one it sees
nothing. The `target`:

| Setting | Default | |
| --- | --- | --- |
| `center`, `radius` | required | The area it wanders about: `[north, east]`, and metres. At least 10 s at its `speed` |
| `start` | the `center` | `[north, east]`, within the area. Counted from the world's zero like everything here, where the simulator's is counted from the center |
| `speed` | 0.5 | m/s over the ground, 0 to 3. The current does not carry it |
| `seed` | 1 | Another whole number, another track. The simulator makes another track of the same number |

It turns every 10 s, by up to 45 degrees at random, or to the center where it would leave its area. It
needs room to turn, so it swings out of the area by a few metres at 1 m/s, and by up to 20 m at 3 m/s.

A vehicle's battery takes the simulator's settings, with the same names and defaults, such as
`"auv1": { "start": [0, 0, 1], "battery_wh": 1000, "payload_w": 60 }`:

| Setting | Default | |
| --- | --- | --- |
| `battery`, `battery_wh` | 1, 500 | Starting charge, 0 to 1, and capacity |
| `hotel_w`, `payload_w` | 20, 30 | Watts, drawn all the time and while the payload is on |
| `propulsion_w` | 100 | Watts at 1 m/s. Grows with the commanded speed cubed |

## The platform below the Core

`bridge/vehicle.py` is what a real vehicle's frontseat would be. It has the last word:

- It turns yaw, speed and depth into the thrusters and fins of HoloOcean's vehicle.
- No word from the Core for 1 s: it stops, surfaces and turns the payload off. It follows again
  when the Core is back.
- A flat battery: the same, and `autopilot.engaged` is false for good.
- The platform stop: type `stop` where the bridge runs, or `stop auv1` for one vehicle. The same as
  a flat battery: no Core can undo it, and only a new start of the bridge flies again.
  `poseidon stop` is milder: it ends the mission, and the Core takes the next one.
- A torpedo surfaces without power: its propeller stops and it floats up, 10 m in about a minute.
- A vehicle follows one Core. Another is ignored until the first has been silent for 1 s.

The bridge's code counts in metres, seconds, newtons and radians: yaw clockwise from true north, pitch
nose up. The autopilot aims for no depth above 0.4 m, because HoloOcean cuts a thruster that is out of the
water, and HoloOcean clamps each thruster of a `HoveringAUV` at 77.5 N. The world runs at real time and no
faster, because a Core ticks by the clock. The silence of a Core is timed by that clock too, since the world
may run slower.

## The wire

One text datagram each way, fields separated by spaces, with the whole state: the next one
replaces a lost one, and either half can restart at any time. The first word is the wire's version,
`v4`. A half of another version is not understood: the bridge says that it refused a command, and the
Core that it hears no telemetry. Build the adapter from the checkout that the bridge runs from. Yaw is
in radians, clockwise from true north.

| | Fields | When |
| --- | --- | --- |
| Core to bridge | `v4`, vehicle, yaw, speed, depth or `-`, payload `0` or `1` | Every tick |
| Bridge to Core | `v4`, north, east, depth, yaw, speed, engaged, battery, payload, connected, slowest and top speed, yaw rate in radians/s, the current's north and east, target in sight `0` or `1`, its north, east, course and speed. The last four are 0 while none is | Every tick of the world, 30 Hz |

A Core with a link by sound has a second socket for it, with these datagrams. The bridge has the modem:
it says when to speak and holds a frame back for as long as its bits take.

| | Fields | When |
| --- | --- | --- |
| Core to bridge | `v4`, vehicle, `modem` | Every 0.4 s. A modem belongs to one Core until that has been silent for 1 s |
| Bridge to Core | `v4`, `modem`, largest frame in bytes, seconds from turn to turn | The answer |
| Bridge to Core | `v4`, `turn`, its number | The vehicle's turn begins |
| Core to bridge | `v4`, vehicle, `modem`, the turn's number, the frame in hexadecimal | At once: after 0.2 s it is too late, and the bridge says so. A silent robot sends nothing |
| Bridge to Core | `v4`, `heard`, seconds the frame took, the frame in hexadecimal | A frame came in |

A surface vehicle's Core commands no depth: it says `-`. The bridge refuses that for a vehicle
that dives, and a depth for one that does not. The surface plugins' adapter passes no `nav.depth` on.

While nobody commands, the adapter sends what is safe: `v4 auv1 nan 0 0 0`, or for a
surface vehicle `v4 usv1 nan 0 - 0`. That is stop, surface and
payload off, and `nan` holds the yaw. Each field is so on its own, and a setpoint that is not a
number counts as not commanded.

The Io adds the `max_depth` of `platform.spec`, 100 m. That is its own choice, the simulator's:
HoloOcean has no limit. No deeper setpoint reaches the bridge. It never reports `nav.altitude`.
It declares `detector.contact` for every vehicle, also for one without a `detector_range`, so that a
mission can read a scout's. So no other Io beside it can declare `detector.contact` (#553).

HoloOcean has no battery or radio, and no sensor that reports other vessels: the bridge stands in with the
simulator's. Its own current hardly
moves a vehicle, so the bridge asks it for a stronger one: `Vehicle.felt()` in `bridge/vehicle.py`.
HoloOcean's torpedo neither floats nor sinks by itself, so the same current also floats it up:
`BUOYANCY` in `TorpedoAUV`. To drift a torpedo at 0.27 m/s the bridge asks for about 7.7 m/s, and
that turns a moving torpedo down-current. The autopilot steers against it.
