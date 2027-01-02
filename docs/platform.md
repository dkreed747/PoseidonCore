# Platform layer

The **platform profile** is the set of world keys the loaded Ios declare. It stands between the
tree and the vehicle. Behaviors bind to key names, so they run unchanged on any platform whose Ios
declare the keys they use: the simulator, HoloOcean, hardware.

Poseidon Core and Forge know no key and no vehicle. What a position is, and what the keys are
called, is a **domain**: one header that Io and behavior plugins share.

```mermaid
flowchart LR
  subgraph core["Poseidon Core (backseat)"]
    tree["Tree"]
  end
  subgraph platform["Platform (frontseat): one Io, or one per service"]
    nav["Nav"]
    ap["Autopilot"]
    eng["Engineering"]
    pay["Payloads"]
    comms["Comms"]
  end
  platform -->|"telemetry, pushed"| tree
  tree -->|"setpoints, after every tick"| ap
  tree -->|"payload.enable"| pay
  ap -.->|"autopilot.engaged = false: the platform took over"| tree
```

## The marine and UUV domains

What every vehicle at sea has is declared once, by service, in
`plugins/marine/include/marine/platform.hpp`. `plugins/uuv/include/uuv/platform.hpp` adds what only
an underwater vehicle has: depth. Speeds are m/s, depth is metres, positive down.

**A yaw and a course are radians, clockwise from true north, from 0 to 2π:** east is 1.571, south 3.142,
west 4.712. Degrees × 0.017453 are radians. `marine::wrapped(angle)` brings any angle there, and
`marine::shortest_turn(now, wanted)` is the short way round. Only latitude and longitude are degrees. A yaw
beyond one turn, such as 90, is refused by the behaviors, `sim` and the HoloOcean bridge. A smaller number
in degrees cannot be told from radians.

What was in degrees has a new name, so that the old one is refused and not misread:

| Before Dec 23, 2026, in degrees | Now, in radians |
| --- | --- |
| Keys `nav.heading`, `autopilot.heading` | `nav.yaw`, `autopilot.yaw` |
| Key `autopilot.turn_rate`, degrees/s | `yaw_rate` in `platform.spec`, radians/s |
| Ports `heading`, `heading_setpoint` of the behaviors | `vehicle_yaw`, `yaw_setpoint` |
| Settings `heading`, `turn_rate` of `sim`, and `heading` in a HoloOcean world file | `yaw`, `yaw_rate` |
| `course` of `marine.Contact` | `course`, optional. A plugin with the old type is refused at load |

| Type | Fields | |
| --- | --- | --- |
| `marine.LocalPosition2D` | `north`, `east` | Metres from the origin of the platform's local frame. What a place near the vehicle is given in |
| `marine.GeoPosition2D` | `latitude`, `longitude` | Degrees, WGS 84. What a mission is planned in, and what vehicles with different origins agree on |
| `marine.Contact` | `id`, `position`, `course`, `speed` | Another vessel, as a detector reports it: the reporter's own number for it, a `marine.GeoPosition2D`, radians and m/s over the ground. Its age is the key's. `course` and `speed` are optional: a vessel seen once has neither yet |
| `marine.Velocity2D` | `north`, `east` | m/s over the ground |
| `marine.Level` | `depth`, `altitude` | How deep to be, or how high above the seabed, in metres: one of the two. A behavior's port, not a key |
| `marine.LocalCircle`, `marine.GeoCircle` | `center`, `radius` | An area: a `marine.LocalPosition2D` or a `marine.GeoPosition2D`, and metres. Neither field may be left out. A port, not a key |
| `marine.PlatformSpec` | `type`, `min_speed`, `max_speed`, `yaw_rate`, `max_depth` | What the vehicle is and can do: see "What the vehicle can do" |
| `marine.VehicleType` | `Unknown`, `Surface`, `Underwater` | `Unknown` is one that was left out |
| `uuv.DepthBand` | `shallowest`, `deepest` | Metres, both ends included. One left out sets no limit |

```cpp
#include "uuv/platform.hpp"                 // CMake: find_package(PoseidonUuv REQUIRED), then
                                            // target_link_libraries(my_plugin PRIVATE Poseidon::uuv)
.telemetry = marine::nav().telemetry,       // an Io for one service
.telemetry = (marine::nav() + uuv::depth()).telemetry,   // for two
.telemetry = uuv::platform().telemetry,     // an Io that is the whole platform
In<marine::LocalPosition2D> position{this, "position", "", Ref{"nav.position"}};   // a behavior
In<double> vehicle_depth{this, "vehicle_depth", "", Ref{"nav.depth"}};
```

A plugin for a surface vehicle includes `marine/platform.hpp`, links `Poseidon::marine`
(`find_package(PoseidonMarine)`) and takes `marine::platform()`, which has no depth.

Services: `marine::spec()`, `nav()`, `autopilot()`, `engineering()`, `payload()`, `comms()`,
`detector()` and `uuv::depth()`. `platform()` has all but `detector()`, which may come from an Io of its own. An
Io that sees other vessels adds it, `marine::platform() + marine::detector()`. So does one that sees none, on
a robot that reads the contacts of others: see "A contact that another robot sees". Only one Io of a robot can
declare `detector.contact`, and beside `sim` or `holoocean` it is that one (#553). Each has `.telemetry` and
`.commands`.

| Key | Type | Direction | Meaning |
| --- | --- | --- | --- |
| `platform.spec` | marine.PlatformSpec | up | What the vehicle is and can do |
| `nav.position` | marine.LocalPosition2D | up | Where the vehicle is |
| `nav.geo_position` | marine.GeoPosition2D | up | The same place on the Earth. Shared with the other robots, where it is good for 60 s |
| `nav.depth` | float | up | How deep it is. UUV only |
| `nav.altitude` | float | up | How high above the seabed. UUV only. An Io always declares it, and pushes nothing while it cannot tell, such as out of its sensor's range |
| `nav.yaw` | float | up | Where the vehicle points, radians |
| `nav.speed` | float | up | Speed over ground |
| `nav.current` | marine.Velocity2D | up | How the water moves. A platform that cannot tell leaves it out |
| `autopilot.engaged` | bool | up | The platform is following the setpoints |
| `engineering.battery` | float | up | Charge left, 0 to 1 |
| `payload.active` | bool | up | The payload is on |
| `comms.connected` | bool | up | A link to an operator is up |
| `detector.contact` | marine.Contact | up | The nearest vessel in sight. Shared with the other robots, where it is good for 60 s. An Io without a detector declares it to read theirs, and pushes nothing |
| `autopilot.yaw` | float | down | Where to point, radians |
| `autopilot.speed` | float | down | Through the water |
| `autopilot.depth` | float | down | How deep to be. UUV only |
| `payload.enable` | bool | down | Turn the payload on |

- On its own robot every key ages out after 1 s, but for `platform.spec`: an Io may push it once. Silent
  telemetry reads as unset. A setpoint nobody rewrites is released: see below.
- The platform's Io sets the origin of the local frame and reports both positions.
  `marine::to_geo(origin, position)` converts, `marine::to_local(origin, place)` is the way back,
  and the `geo_origin` setting of `sim` is that origin. That of `holoocean` is the origin of its world, and
  `local_origin` is where in the world the vehicle's own is. Without a `geo_origin` they report no `nav.geo_position`, and a node that reads it fails.
- A behavior that goes to a place comes in two: `GlobalMoveToWaypoint`, `GlobalDrift` and `GlobalLoiter`
  take a latitude and longitude, `LocalMoveToWaypoint`, `LocalDrift` and `LocalLoiter` metres. They fly
  alike, and this page writes `MoveToWaypoint`, `Drift` and `Loiter` for both. A Global one brings
  vehicles with different origins to one place, and needs `nav.geo_position`:

  ```yaml
  type: GlobalMoveToWaypoint
  ports: { target: { latitude: 41.5222, longitude: -71.3378 }, level: { depth: 5 } }
  ```
- Under water every behavior that goes to a place needs a `level`: `{ depth: 5 }`, or
  `{ altitude: 5 }` for metres above the seabed, which needs a platform that reports `nav.altitude`.
  Neither or both is refused before the flight. [How an altitude is flown](#an-altitude-above-the-seabed).
- [The platform keeps the vehicle safe](#who-keeps-the-vehicle-safe). It may ignore setpoints at any time and says so with
  `autopilot.engaged`. The Core cannot refuse.
- There is always a way to stop the robot: the operator stops it at the platform, not through the
  tree. The platform halts, reports `autopilot.engaged = false`, and no setpoint moves it.
- A mission reacts with a guard on `autopilot.engaged` around all of it, as in `demo/mission.yaml`: it
  fails once the platform has taken control. A guard on `engineering.battery` around the plan, in a
  `Fallback`, turns it for home.
  The check `PlatformReady` asks about both, for where there is no child to stop.
  `BatteryAboveReserve` asks about the battery alone, `InsideDepthBand` about the depth, and
  `GlobalInsideArea`, `GlobalOutsideArea` and their `Local` twins about the place.
  The decorators `Guard`, `GuardAbove` and `GuardBelow` ask about any `bool` or `float` key, and stop their child.
- A platform must also make itself safe when the Core goes silent. A dead Core calls no Io.
- `RunPayload` holds the payload on for as long as it runs, and never finishes. So it goes in a
  `Parallel` that ends with the behavior that drives, whether that succeeds or fails, as on the
  demo's survey leg:

  ```yaml
  type: Parallel
  ports: { successes: 1, failures: 1 }
  children:
    - type: RunPayload  # first: a track and `poseidon state` name the one that started last
    - type: LocalMoveToWaypoint
      ports: { target: { north: 15, east: 73 }, level: { depth: 5 } }
  ```

  It fails, with a fault, once the payload has been off, or silent, for `within` seconds (5 if
  left out), and the leg fails with it. To try the payload again first, put a `Retry` around it.

### Who keeps the vehicle safe

The platform does. Poseidon is the layer above it, and plans.

| Layer | Holds |
| --- | --- |
| Platform | The tight control loops, the hard limits, a stop that always works, and a safe state when the Core goes silent. It may take over at any time |
| Main tree | All that a mission can plan for. A low battery is a condition with a branch of its own |
| Fallback tree | What nobody planned for. Optional, short and simple. It can fail too, and moves nothing once the platform has taken over |
| Core | Runs the trees, passes their commands on and reports. It enforces no limit of the vehicle |

- **A condition is a tool, not a guarantee.** `InsideDepthBand` or `GlobalInsideArea` holds while the
  tree asks it, ten times a second at most, and ends in what the tree says. A depth or a line that the vehicle must
  never pass is the platform's.
- **The Core does not know that the platform has taken over.** The platform says so in
  `autopilot.engaged`, and a guard or a condition has to read it. A mission without one goes on, and its
  commands move nothing.
- **A platform without a fence has none**, unless its Io adds one. An Io may limit a command before it
  sends it on, as those here limit the depth.

### What the vehicle can do

Its Io says it once, in `platform.spec`. Behaviors plan within it, so a mission says nothing about it.

| Field | | What the behaviors do with it |
| --- | --- | --- |
| `type` | `Surface` or `Underwater` | Nothing yet. It is for other robots (#52) |
| `min_speed` | m/s through the water. Slower, it does not steer. 0: it turns on the spot | Never go slower while they drive |
| `max_speed` | m/s through the water | Never go faster, and correct for a current with the speed it really has. A faster `speed` is flown at this one, with one fault in a run: `a speed of 5 m/s is too fast: this vehicle goes 2 m/s at most` |
| `yaw_rate` | radians/s, at most π: how fast it turns at `min_speed`, loaded and to both sides, rounded down | Slow down for a turn. Too low only costs time. Too high, and the vehicle can circle a waypoint forever, without a fault |
| `max_depth` | Metres. Left out: it cannot dive, and the underwater behaviors refuse the specification | Fail on a deeper `level`, before they command anything: `a depth of 60 m is too deep: this vehicle goes to 50 m at most` |

```cpp
ingest.push("platform.spec", marine::PlatformSpec{.type = marine::VehicleType::Underwater,
                                                  .min_speed = 0.7, .max_speed = 2.5,
                                                  .yaw_rate = 0.08, .max_depth = 200});
```

A field left out fails every behavior that reads it, with a fault that names it. Only the platform knows
these numbers, so a mission that is too deep compiles, and fails where its first leg begins.

### What an Io must do while nobody commands

The Core tells an Io which of its commands somebody commands now, and no more. What is safe is the
Io's to decide, because processing the commands is its job. Behaviors rely on one part of it: they
stop writing, and the vehicle stops. So that part is a rule for every Io, and the rest each Io
chooses and says in its own document.

| Nobody commands | Every Io | `sim` and `holoocean` |
| --- | --- | --- |
| `autopilot.speed` | Stops the vehicle | Stop. It drifts with the water |
| `payload.enable` | Turns the payload off | Off |
| `autopilot.depth` | Goes to a depth that is safe | Surface. A torpedo that nobody drives floats up |
| `autopilot.yaw` | Chooses | Hold the yaw the vehicle has |

- In `send`, `commands.value_or("autopilot.speed", 0.0)` is the setpoint, or 0 while nobody commands
  it. `commands.get(key)` is null then, so it needs a test before each use.
- Nobody commands a key:
  - 1 s after a flying tree last wrote it;
  - once the node that wrote it last is stopped, such as by a branch that takes over;
  - from the first tick after a stop, or after a tree that ended with none to follow it.
- A Core that ends in order calls `send` once more, with nobody commanding. One that is killed cannot.
- In both, each command is safe on its own. A yaw without a speed turns a vehicle whose
  `min_speed` is 0 on the spot, and a speed without a depth drives it at the surface.
- In both, a setpoint that is not a finite number counts as not commanded.

## A surface vehicle

`MoveToWaypoint`, `Drift`, `Loiter`, the simulator and the HoloOcean adapter are each built twice
from one source, under the same names: with depth, and without it. Each build is in a plugin
directory of its own, and the platform file names the one this vehicle needs:

```yaml
core: { plugins: surface }   # left out: the default directory, an underwater vehicle's
```

| | Underwater | Surface |
| --- | --- | --- |
| Directory in the image | `/opt/poseidon/lib/poseidon/plugins`, the default | `/opt/poseidon/lib/poseidon/surface` |
| In a build tree | `build/dev/plugins` | `build/dev/surface` |
| Keys of `sim` and `holoocean` | `uuv::platform()` | `marine::platform()`: no `nav.depth`, no `autopilot.depth` |
| A behavior's `level` | Required | Left out. One that is given is refused: `port 'level' must be left out: a surface vehicle has no depth` |
| Nobody commands, flat battery, operator's stop | Stop and surface | Stop |

```sh
POSEIDON_PLUGINS=build/dev/plugins POSEIDON_TREES=demo/trees \
  build/dev/apps/poseidon-core/poseidon-core demo/surface.yaml track.csv demo/surface-platform.yaml
```

- The name is of a directory beside the default one: `lib/poseidon/plugins` of the installed Core, or
  the one in `POSEIDON_PLUGINS`, which a build tree needs for any vehicle. Where both are given, the
  platform file has the last word. A path is refused, and so is a directory that is not there.
- A directory for a vehicle of your own: mount it at `/opt/poseidon/lib/poseidon/<name>`, with every
  plugin the vehicle needs in it. Nothing is loaded from the default one then.
- `RunPayload`, `BatteryAboveReserve`, the checks of an area and the decorators know no depth, so one build of
  them is in both directories. `InsideDepthBand` is in the underwater one only.
- One saved subtree serves both: its `level` input is an `optional<marine.Level>` that it passes on. An
  underwater vehicle still refuses the mission that leaves it out, at the behavior that needs it.
- The fallback tree leaves `level` out too, or the Core does not start:
  `deploy/config/surface-fallback.yaml`.
- `port 'level' is required` for a surface mission means that the underwater plugins are loaded:
  the platform file lacks `plugins: surface`. The Core prints the plugin directory as it starts.
- A plugin of your own that a surface vehicle needs goes in or below the surface directory:
  `deploy/surface/` is mounted there. Never load both directories: the second behavior of a name is
  refused, and the Core does not start.
- To build your own behavior for both, see `Depth` in `plugins/behaviors/src/behaviors.cpp` and the
  two targets in its `CMakeLists.txt`.

## How the behaviors steer

`MoveToWaypoint`, `Drift` and `Loiter` fly a vehicle that turns on the spot and one that must move
to turn, such as a torpedo, from its `platform.spec`.

- **The turn.** `min_speed` and `yaw_rate` give the tightest circle the vehicle can fly: 0.7 m/s at
  0.0873 radians/s, which is 5 degrees/s, is a radius of 8 m. A behavior slows down as far as the turn
  onto its point needs, and never below `min_speed`. When the point is inside that circle, the vehicle
  first drives straight on until it is not.
- **The current.** A behavior heads up-current of its course by as much as `nav.current` sets it off.
  Without that key it takes still water: tracks curve, and a `Loiter` circle sits down-current.
- **A circle in a current.** Down-current the vehicle must turn faster, so `Loiter` slows down until
  `(speed + current)² / speed` is at most yaw rate × radius. Where no speed will do,
  it reports one fault and flies as near to the circle as it can.
- **The way it faces on arrival.** With a `yaw`, `MoveToWaypoint` drives to within half its `radius`, stops,
  turns, and is done within 0.1 radians (6 degrees) of it. It does not hold its place meanwhile: it
  coasts, and a current carries it. Out of the `radius` before it faces that way, it drives back, as often as
  it takes, and reports one fault in a run. In a current that never leaves it the time to turn it would go on
  for ever, so give it a `Timeout`, and a `radius` wide enough for the turn. In `sim`, which turns
  10 degrees/s, a `radius` of 3 m was enough for any `yaw` in 0.1 m/s, and 7 m in 0.3 m/s.
- **Too strong a current.** Each behavior reports one fault in a run and drives on into it. Give it
  a `Timeout`.

| On a vehicle that must move to turn | |
| --- | --- |
| `MoveToWaypoint`, there but not yet at its depth | Circles through the target until it is. One that turns on the spot stops and waits |
| `MoveToWaypoint` with a `yaw` | Fails before it sets out: `a yaw at the target needs a vehicle that turns on the spot: this one steers from 0.7 m/s up`. Lining up on the way is #324 |
| `Drift` | Also drives until it is at its depth. Then its propeller is off, as on any vehicle. An area smaller than its turning circle it leaves by about the width of that circle |
| `Loiter` on a circle tighter than its own | Fails: `a radius of 5 m is too tight: this vehicle needs at least 8.1 m to turn` |

`MoveToWaypoint` is at its level within its `radius` or 1 m, whichever is less.

**To hold a place at depth on a torpedo, use `Loiter`.** A torpedo is slightly buoyant, so it comes up
when it stops. `Drift` lets it rise and drives it down again, over and over. `Loiter` keeps it
moving. When it starts from the center, the first turn may take it out past its circle.

### An altitude above the seabed

With `level: { altitude: 5 }` a behavior commands `autopilot.depth`, worked out anew in every tick from
`nav.depth` and `nav.altitude`, so the vehicle follows the seabed below it.

| | |
| --- | --- |
| `nav.altitude` has no value, from the start or for 1 s on the way: out of the sensor's range, or not measured | The behavior fails: `an altitude needs 'nav.altitude', which has no value: ...` |
| The seabed falls away until the altitude is below `max_depth` | It fails: `an altitude of 5 m is too low here: the seabed is 60.0 m deep, and this vehicle goes to 50 m at most` |
| The water is shallower than the altitude | It drives at the surface, and that counts as there. One fault in a run says so |

- Push `nav.altitude` as often as `nav.depth`. The two are added, so with an old altitude a diving vehicle goes
  too low, by its dive rate times the age, and a value up to 1 s old is taken.
- At the surface the seabed can be out of range. Then dive with a leg at a depth first.
- To go on without the seabed, put the leg in a `Fallback`, with the same leg at a depth behind it.
- A fallback tree gives a depth. After a restart the Core does not wait for `nav.altitude`, so an altitude there
  can fail in its first tick.
- **It is no protection against the seabed.** The behavior knows what is below the vehicle, not the slope
  ahead. Keeping clear of the bottom is the platform's.
- An Io that declares its keys one by one, not with `uuv::depth()`, declares `nav.altitude` too, also
  when it never reports it. Without it the underwater behaviors do not compile.

## The simulator

`plugins/sim` is the Io named `sim`: a kinematic vehicle with rate limits, an ocean current and a
battery, underwater or on the surface. It has no thread. Each `send` advances it to the
tick's time, so the same ticks always give the same track, however fast they are run. Only a target
with a `starts` has it read the wall clock. The track does
depend on the tick period: 10 Hz and 20 Hz runs differ slightly.

| Setting | Default | |
| --- | --- | --- |
| `start`, `depth` | `{ north: 0, east: 0 }`, 0 | Where it is at first: a `marine.LocalPosition2D`, and metres. A field left out is 0. `depth` is underwater only |
| `geo_origin` | none | A `marine.GeoPosition2D`: where on the Earth the local frame's zero is. Not a pole |
| `yaw` | 0 | Where it points at first, radians, from -2π to 2π |
| `current` | `[0, 0]` | Ocean current `[north, east]`, m/s |
| `max_speed`, `acceleration` | 2, 0.5 | m/s, m/s² |
| `min_speed` | 0 | m/s through the water. Slower than this the vehicle neither turns nor dives, but it floats up when told to. A torpedo: 0.7 |
| `yaw_rate`, `dive_rate` | 0.1745, 0.5 | radians/s, m/s. The first is 10 degrees/s. `dive_rate` is underwater only |
| `max_depth` | 100 | Metres. It goes no deeper, whatever it is told. Underwater only |
| `seabed` | none | Metres: how deep a flat seabed is. The vehicle goes no deeper, and reports `nav.altitude`. Without it there is none to report. Underwater only |
| `rise_rate` | 0 | m/s. How fast it floats up while it is slower than `min_speed`, whatever depth it is told. A torpedo: 0.15. Needs a `min_speed` above 0. Underwater only |
| `battery`, `battery_wh` | 1, 500 | Starting charge, capacity |
| `hotel_w`, `payload_w`, `propulsion_w` | 20, 30, 100 | Watts. Propulsion is at 1 m/s and grows with speed cubed |
| `stop_at` | 0 | Seconds: when the operator stops the vehicle. 0 is never |
| `target` | none | A vessel that no Core drives: see "A target to detect". Needs a `detector_range` and a `geo_origin` |
| `detector_range` | 0 | Metres: how near the target must be for the vehicle to see it. 0 is no detector. Needs a `target` |

- Settings come from a platform file, one map per Io name: `sim: { current: [-0.1, 0.25] }`.
  `poseidon-core <mission.yaml> <track.csv> <platform.yaml>` reads it. See `demo/platform.yaml`.
- The simulator's frontseat override: on a flat battery, or from `stop_at` on, it stops, surfaces
  and reports `autopilot.engaged = false`, whatever the tree commands, for good.
- To inject a fault, edit the platform file: a small `battery` turns the demo for home,
  `stop_at` takes the vehicle away from it, and a low `max_speed` makes it too slow for its time limit.
  See `demo/fault.yaml` and `demo/slow.yaml`.
- The file names the Ios that run. With two platform adapters loaded, say the simulator and one
  mounted beside it, name the one to run. A file that names none runs every loaded Io. The Core prints each loaded
  Io that it leaves out.
- The same file holds the Core's own settings under `core:`. `fallback` names the mission file,
  beside it, that takes over when a mission fails, unless the mission says `fallback: none`.
  `max_seconds` is the longest a mission may run, above 0. Without it a mission has no limit. A
  mission that goes on after a restart has all of it again, so three restarts can make it four
  times as long: mind the battery. One file
  can serve both a headless flight and a Core that serves the API: each says at its start which
  settings only the other one uses.
- `track` under `core:` lists the telemetry keys that `poseidon-core <mission.yaml> <track.csv>`
  records every tick: `track: [nav.position, nav.depth]`. A key is a number, a bool,
  written 0 or 1, or a struct of them with a column per field, at any depth: `nav.position.north`.
  An optional field that holds nothing has an empty cell.
  A key's cells are empty while it has no value or one past its max age, and the Core
  names each key that had none in the whole flight. Without `track` the
  track has the time and the running behavior only, the Core says so, and `demo/plot.py` has no
  position to draw.
- `real_time: true` under `core:` has `poseidon-core <mission.yaml> <track.csv> <platform.yaml>`
  tick ten times a second by the clock, as a Core that serves the API always does. Set it when an Io
  has a thread of its own, such as one for a real device: without it the ticks run as fast as the
  machine, the mission does not wait for its first telemetry, and what the device said is past its max age at once. Nobody can stop such a flight but by
  ending the process, so it is for the bench and for CI, not for the water.
- `watchdog_seconds` under `core:` is how long the Core may go without a tick before it ends itself:
  2 by default, from 0.5 to 3600. The end comes 1 to 1.5 times that after the last tick. A client
  that stops reading its replies loses its link after half of it, 5 s at most, so more seconds help
  a client on a slow link. The thread that answers clients has five times as long, and
  so has a Core that was told to end and waits for a save or an Io. A node or an output that blocks
  would otherwise leave a Core that answers nobody, a stop included.
- `state` under `core:` is a folder, beside the file unless absolute, where the Core records the
  mission in flight, how far it is and what its start gave its inputs. In flight it writes there
  when the progress has changed, up to once a second, and at least every 10 s, which counts for an SD card. A Core that finds
  such a record at its start was interrupted. It raises a fault, and says in its log and in
  `poseidon state` what it does and why:

  | What flew | What flies after the restart |
  | --- | --- |
  | A mission, restart 1 to 3 in a row | The mission, at the leg it was on |
  | A mission that cannot go on, as when its edits could not be saved, or restart 4 | The fallback tree |
  | The fallback tree, restart 1 to 3 in a row | The fallback tree |
  | The fallback tree, restart 4 | Nothing, until you start a mission |
  | A mission with `fallback: none` | The same, but nothing where the fallback tree would fly |
  | Any, last seen flying more than 5 minutes ago, or nobody knows when | Nothing, until you start a mission |
  | Any, with `restart: idle` | Nothing, until you start a mission |

  A new mission counts from 0, and so does a Core that has been up for an hour. Time switched off
  does not count. The tree first waits until each telemetry key that one of its nodes needs has a
  value, 10 s at most, and `poseidon state` names those keys. A key that never came is a fault. A
  stop ends the wait. Without `state` the Core starts idle and remembers nothing, and `restart` is
  refused.
- **What last flew more than 5 minutes ago does not fly by itself, and neither does its fallback
  tree.** The Core stays idle until you start a mission, which then begins at its beginning. So a
  vehicle that lost power at sea waits when you switch it on later on deck. While a tree flies, the
  Core notes that in `state` every 10 s.
- **The same goes where the Core cannot know how long ago it was.** After a power cut it needs the
  computer's clock. One without a battery stands still while the computer is off. The Core notices
  that and stays idle, also at sea. A vehicle that is to go on after a power cut needs a clock with a
  battery, or one that is set, as by GPS, before the Core starts. Keep the battery clock in step with
  the system's time: one that is behind looks as if it had stood still. After a power cut of a few
  seconds the vehicle stays idle too, as the Core cannot tell that from such a clock.
- **Within the 5 minutes a vehicle goes on wherever it is.** To switch it on again on deck so soon,
  take the power off its propulsion or put the autopilot in manual. Then switch it on, and run
  `poseidon stop` before you give the propulsion back. With `restart: idle`, set before the vehicle
  goes to sea, it always waits on deck. It also waits at sea: after a crash in flight neither the
  mission nor the fallback tree flies, and nothing brings the vehicle home.
- **A disk that refuses to write, as a card that has become read-only does, ends the mission at the
  next start.** The Core can then neither count the restart nor remove the record. Within 5 minutes of
  the first refused write the fallback tree flies, also after a stop and a clean end. Later nothing
  flies, also after a crash at sea. The Core tries for a second at most, so a healthy disk that is
  slower than that at boot ends the mission too. Repair the disk.
- **A disk that refused to write and is healthy again within those 5 minutes leaves an old record.** A
  mission you stopped then goes on. So does one that had failed, one that a restart had left idle, and
  one you edited after the disk began to refuse, as it was before that edit. After such a fault, delete the file `interrupted` in
  the `state` folder.
- **A `state` folder that cannot be written is a fault at each start,** before any mission.
  `poseidon state` counts it, and the log says what it is. The Core starts all the same. See to the
  disk before you fly.
- **Where to put `state`.** A Docker volume, as in `deploy/compose.yaml`, keeps the folder when the
  container is replaced. It is still a folder on the disk of the computer, so it is full or read-only
  when that disk is. A partition of its own keeps logs and images from filling it. A drive of its own
  also outlives trouble with the system disk.
- A mission is refused while its fallback tree cannot be made, such as when a device that one of its
  nodes opens is missing. The refusal says which node and why.
- `comms.connected` is true within 1 m of the surface, so always on a surface vehicle.
- An unknown setting, a value of the wrong shape, a negative depth, rate, power or capacity, a
  `yaw_rate` of 0 or above π, a `max_speed` of 0, a `min_speed` above `max_speed`, a `depth` of more than `max_depth` or `seabed`, a `seabed` of 0, or a `battery` outside 0 to 1 fails at startup.
  So does a setting that would do nothing without another: the table says what needs what.

### A target to detect

```yaml
sim:
  geo_origin: { latitude: 60, longitude: 5 }     # this vehicle's own
  detector_range: 150
  target:                                        # the same in the file of every Core
    center: { latitude: 60.002, longitude: 5 }   # of the area it wanders about. Required
    radius: 100                                  # of the area, metres
    start: { north: 0, east: 0 }                 # metres from the center
    speed: 0.5                                   # m/s
    seed: 1                                      # another seed, another track
    starts: 2026-12-31T20:00:00Z                 # when it sets out. Left out: when the Core does
```

- The target holds its speed and turns every 10 s: up to 45 degrees at random, or to the center where
  it would leave its area. It is no Core and answers nobody.
- While it is nearer than `detector_range`, over the ground and whatever the vehicle's depth, each tick
  reports it on `detector.contact`, as it is and without noise. Out of range the report ages out in 1 s.
  Read it with an `In<std::optional<marine::Contact>>`, which is empty then.
- To see what the vehicle reported, list it in the track:
  `core: { track: [nav.position, nav.geo_position, detector.contact] }`. The contact's cells are filled from the
  first report until 1 s after the last. `nav.geo_position` is where the vehicle is in the contact's own
  terms, latitude and longitude.
- **Two Cores see one target** when both files have the same `target` with a `starts`. Each Core starts
  at a time of its own, so without `starts` each has its target somewhere else. `starts` goes by the
  computers' clocks, may be up to a year ago, and before it the target waits at its start.
  Restart the Cores after their computer has slept: a Core's own clock may have stopped meanwhile.
- Without `starts` a headless flight repeats exactly. With it, it does not.

A contact may have no `course` or `speed`, though the simulator's always has both. Say what your
behavior does then: `contact.speed.value_or(0)` takes a vessel that nobody has timed for one that lies still.

A contact is a place on the Earth. A behavior of your own measures the way there from where the vehicle
is, and never needs the origin of its frame:

```cpp
In<marine::LocalPosition2D> position{this, "position", "", Ref{"nav.position"}};
In<marine::GeoPosition2D> geo_position{this, "geo_position", "", Ref{"nav.geo_position"}};

const marine::LocalPosition2D here = position(ctx);
const marine::LocalPosition2D way = marine::to_local(geo_position(ctx), contact.position);
const marine::LocalPosition2D there{.north = here.north + way.north, .east = here.east + way.east};
```

### A contact that another robot sees

`detector.contact` is shared, so a robot reads what a scout sees by the scout's role. The mission of the
scout says `role: scout`, and the other one binds a port to its key:

```yaml
ports: { contact: $peer.scout.detector.contact }
```

- The scout needs a detector, in the simulator [a target to detect](#a-target-to-detect) and in HoloOcean a
  `detector_range` in [the bridge's world file](#holoocean), and both robots need
  [links to each other](#links-to-other-robots).
- **The robot that reads it needs no detector, and has to declare the key**, as the type comes from there: one of
  its Ios has `marine::detector()` in its `.telemetry` and never pushes it. `sim` does so without a
  `target`, and `holoocean` for a vehicle without a `detector_range`. If none does, the mission is refused: `needs key 'detector.contact' of another robot, which
  nothing declares here`.
- The port is an `In<std::optional<marine::Contact>>`, as for a contact of the robot's own. `sample(ctx).age` is how long
  ago the scout wrote it, the time on the way included.
- **A contact is good for 60 s** here, not for the 1 s it has on the scout, so that lost frames leave no gap. The port
  goes on with the last report after the scout has lost sight of the vessel, and `ContactReported` holds. A vessel at
  1.5 m/s is then up to 90 m from there, so go by the age, as `TagContact` does: it moves the contact on by its
  course and speed, and gives up when the report is older than `oldest`.
- It works by sound alone: a contact fits in a modem's frame of 32 bytes, and the scout's name and role, by which the
  port finds it, come in parts, as does its list of keys. With five shared keys the reader has them all after about ten
  turns of the scout, and later where frames are lost.
- Another robot gets a position to 0.1 m, a course to 0.001 radians and a speed to 1 cm/s, as `marine/platform.hpp` says.
- With several scouts it is the newest report. The `id` is the reporter's own number, so it may change with
  the scout while the vessel is the same.
- **This is for one target.** Where two scouts see two vessels the port jumps between them, and nothing in the
  reading says so: in the simulator and in HoloOcean every target has the `id` 1. Several targets are #175.

### Going after a contact

`TagContact` works out where a contact is now and says when the vehicle has reached it. It does not drive:
beside it, a `GlobalMoveToWaypoint` goes to its `place`. `demo/trees/chase_contact.yaml` has the two as the subtree
`ChaseContact`. In `demo/tag.yaml` a torpedo searches, tags the target of `demo/tag-platform.yaml` with it and
comes home. Written out, its chase is:

```yaml
type: Parallel
ports: { successes: 1, failures: 1 }
children:
  - type: TagContact  # first: it writes the key that the drive reads
    ports: { place: $target_now }
  - type: Repeat      # the target moves on, so there is always another way to go
    ports: { times: 1000000 }
    children:
      - type: GlobalMoveToWaypoint
        ports: { target: $target_now, level: { depth: 5 }, speed: 2.5 }
```

- `target_now` is a key of the mission: `blackboard: { target_now: marine.GeoPosition2D }`.
- `contact` is the platform's own `detector.contact`, or any other key with a `marine.Contact`, such as a scout's:
  [a contact that another robot sees](#a-contact-that-another-robot-sees). Between reports the contact is taken to keep its course and
  speed. One reported without them is taken to lie still.
- Without a contact it fails at once. Wait for one first, with `ContactReported` in a `Retry`, beside a search.
- It fails when the last report is older than `oldest`. What then, such as to search again, is the tree's to say.
- **It may never end.** A vehicle that must keep moving cannot stay on a small spot for `seconds`, and one that is
  slower than the target may never come near. So put a `Timeout` around the chase, as the demo does. Its
  torpedo tags at a `distance` of 3 m, but never at 2 m: at 1 m/s it turns in a circle of 10 m radius.
- After a restart of the Core it goes on to where it last thought the contact was, but tags only once the contact
  is reported again: it cannot know how long the Core was down.
- It knows no depth. How deep the chase is, is the `level` of the drive. Within its own `radius`, 2 m, the drive
  is done and commands nothing, so the vehicle slowly loses that depth. With `seconds` well above 3, give the
  drive a small `radius`, such as 0.3.
- **A tag is as good as the report.** A target that turned since is somewhere else. This is how far off the target
  was at most when it counted as tagged, within 10 m. Each cell is twelve chases by a simulated torpedo, at 1 to
  3 m/s, turning at most 0.1 radians/s, in the current of the demo:

| Target's speed | A report every 10 s | Every 20 s | Every 30 s |
| --- | --- | --- | --- |
| 0.5 m/s | 5 m | 5 m | 7 m |
| 1 m/s | 6 m | 10 m | 15 m |
| 1.5 m/s | 6 m | 9 m | 43 m |

### Scout and tag

`demo/scout-and-tag/` puts the parts above together: two surface scouts and an underwater chaser, joined by a
simulated radio, and one target. The missions, and the command that flies them, are in `docs/site/guide/team.rst`.

- **The missions name no robot and no link.** For another scout, copy `scout1.yaml` to `scout3.yaml`, give it an
  `id`, `name`, `number`, `state` and `geo_origin` of its own, and add it to `scouts` in `fly.sh`. Another link
  changes only `links`.
- `holoocean/` beside them has the platform files and the world for the same missions in HoloOcean. There another
  scout also needs its own `scout3.yaml`, with its `vehicle` and `local_origin`, and that vehicle in `world.json`.
- `fly.sh` serves the Cores, flies them with the CLI and records a track of each robot. It takes copies of the
  platform files, with `starts` set to now and a `medium` of its own.
- The chaser has a detector too, and its mission does not read it. It is how the test knows where the target
  really was at the tag.
- The scouts do not hear of the tag, so an operator, here the script, stops them (#174).
- Nothing keeps the scouts apart: both may follow the target at once.

### Links to other robots

`links` in the platform file names the ways to other robots, any number of them, each with a `type`
from a plugin and that link's own settings. Trees never see them. `plugins/sim` has the type `sim`: a
radio or a sound modem between the Cores of one machine. Two that share a `medium` hear each other.

```yaml
core: { number: 2, state: state }   # with its id and name. The number is from 1 to 254, another one for each robot
links:
  rf: { type: sim, medium: /tmp/rf, range: 1500 }
  sound: { type: sim, medium: /tmp/sound, frame: 32, rate: 100, delay: 0.67, turns: 3, turn: 2 }
```

| Setting | Default | |
| --- | --- | --- |
| `medium` | Required | The whole path of a folder that the Cores share, made if it is not there. At most 85 characters. Who can write in it can speak as any robot, so give it a folder of its own that only the user of the Cores can write in |
| `frame`, `rate` | 1400, 1e6 | The largest frame, bytes, and bit/s. Every frame takes as long as the largest |
| `delay` | 0 | Seconds on the way. The next frame waits for it too, as it does where robots take turns |
| `loss` | 0 | The share of frames that this robot misses, 0 to 1 |
| `range` | 0 | Metres over the ground beyond which this robot hears nobody. 0 is no limit |
| `turns`, `turn` | 1, 1 | How many robots take turns, and which one this is. Give all of a medium the same `turns`, `frame`, `rate`, `delay` and `every` |
| `every` | 0.5 | The least time between two of its frames, seconds |

- The Core says whom it hears, `link rf: hears robot 3`, and who that is once it knows: `robot 3 is auv3,
  with the role scout`. After three silent turns, and at least 3 s, it says `link rf: no longer hears
  robot 3`. A link that loses frames gets more turns, 17 if it loses half and 34 at the most. That is no fault.
- Each robot tells the others whom it hears and at what cost, and passes on what a neighbour
  may not have heard. So every Core has the same map of the team, and says by it how it reaches a robot: `robot 4
  is reached through robot 3`, `robot 4 is reached directly`, or `robot 4 is out of reach`. Each direction
  counts on its own: a robot can be reached by radio while it is heard by sound only, or through a third.
  When this robot no longer hears robot 3 by radio, it reaches it by radio only as a last resort, at
  a `latency_s` of 1350, until robot 3 says again that it still hears this one there.
  Values do not take these ways yet (#190).
- Two robots with one number are named in the log, and nothing of either is read.
- Links need the `state` folder. Each Core counts its starts there, in the file `starts`, and by that count the
  others tell a robot that started again from a message that was long on its way: `robot 3 has started again`. A disk
  that is full or slow does not keep the links closed. If you empty the folder the count begins again,
  which can cost the others about a second of what the robot says.
- Links need a `number` for each operator and supervisor in the authority file too, from 1 to 254, and the
  same in every robot's. By it the others see who holds control of this robot. Where two robots'
  files differ in a number, a name or a role, both Cores log it once and show such a holder by
  number only.
- A mission reads the team from the key `team.peers`: each robot's number, ID, name and role, how long it
  has been silent, the path to it, what it flies and who holds control of it. It is the Core's own key,
  so the platform file cannot have an entry `team`. How to read it: `docs/site/guide/team.rst`.
- A mission can make the robot silent, with the node `StaySilent`: its links send nothing and go on hearing.
  The Core says `goes silent for 600 s at most, and only listens`, and the other Cores `robot 3 goes silent for
  612 s at most, and only listens`, as the time is rounded up on the way. They keep it in reach and send nothing
  through it. **This is not a switch for the radio.** The Core hands out no frames, and that is all: a modem may
  answer pings, and the link `zenoh` keeps its connections alive. Clients of the API still get their answers.
  True radio silence is the platform's job, as the emergency stop is.
- A frame has each key that the robot's plugins mark as `shared` and that is younger than its max age there, as
  many as fit, and the robot's name and role. First come the keys that a mission or fallback tree of a robot in
  reach reads. The name, the role and the list of keys take turns with them after a meeting and when they change,
  five times each. After that they go last. What does not fit goes in a later frame.
- What is longer than a frame goes in parts, one in a frame, and takes turns with the rest, so it holds nothing up.
  All parts have to arrive. A key that needs more than 256 parts or 64 KiB is named once in the log and not sent.
  On frames of 32 bytes a part carries 17, so a long text takes long: **keep a key for a slow link short**. A
  name and a role of up to 13 letters together take 2 frames, and each 17 letters more take another. The list of
  keys has 9 bytes for each shared key, so about every two keys take another too. The most that one key can send
  over such a link is 4352 bytes.
- A value that is past its max age before its last part is sent is given up for a newer one. Where that happens three
  times in a row to a key that is read, or to any while nobody is known to read one, the log names the key: **make it
  shorter or give it a longer max age**. Until then it takes turns from the other keys and never arrives.
- **By sound, let a mission wait for a key of another robot.** The key comes first only once the others have heard
  that the mission reads it, and a mission that has failed reads nothing. `Retry` tries again in the next tick, so
  give it more `times` than there are ticks, and let a `Timeout` say how long to wait:

  ```yaml
  type: Timeout
  ports: { seconds: 600 }
  children:
    - type: Retry
      ports: { times: 1000000 }
      children:
        - type: ContactReported
          ports: { contact: $peer.scout.detector.contact }
  ```

  Or put the node that reads the key first in a `Fallback` with `memory: false`, and after it what to do meanwhile.
- Another robot reads such a key as `$peer.<role>.<key>`, if a plugin of its own shares a key of that name
  and type.
- A shared key has a max age of its own for the other robots, the last number in
  `shared(telemetry("nav.geo_position", ..., 1), 60)`. It is a time in which a few values come over the
  slowest link, and no longer than an old value is of use. The vehicle itself goes on by the key's own, here
  1 s. A node that wants a younger value asks its port for the `sample`, which has the true age.
- Links open in a Core that serves the API only. A headless flight leaves them closed, with
  `real_time` too.
- `range` needs a `geo_origin` in the `sim` of every robot. One without it, or beside another platform
  Io, does not say where it is: it hears everybody, and everybody hears it. A link with a `range` that
  cannot work says so when it opens.
- Containers share a volume: `deploy/compose.yaml` mounts one at `/var/lib/poseidon/links`, a folder of
  the image that its user can write in.
- Robots that do not take turns never disturb each other, however many speak at once.

#### Robots on a network

The type `zenoh` of `plugins/zenoh`, in the image too, joins Cores on different machines by Wi-Fi, radio or
cable. On robot 1, at 192.168.1.11, and on robot 2:

```yaml
links:
  wifi: { type: zenoh, listen: [tcp/0.0.0.0:7450] }
```

```yaml
links:
  wifi: { type: zenoh, listen: [tcp/0.0.0.0:7450], connect: [tcp/192.168.1.11:7450] }
```

| Setting | Default | |
| --- | --- | --- |
| `listen` | None | Where other robots reach this one: `tcp/<address>:<port>` or `udp/<address>:<port>`, a list. `0.0.0.0` is every network of the machine |
| `connect` | None | The robots to connect to, a list. It needs this or `listen`. A `tcp/` one may have a name in place of the address |
| `frame` | 1400 | The largest frame, bytes, 65536 at the most |
| `every` | 0.5 | The time between two of its frames, 0.05 to 60 seconds. A robot counts as lost after three of the longest `every` on the link, more where frames are lost, so one that speaks seldom makes every loss slower to notice |

- One of two robots has to connect to the other. All that connect to one robot find each other through
  it: of any two, one has to `listen`. So a robot also connects to addresses that others tell it.
- The Core says `link wifi: hears robot 1` when it works. If it does not, that is no fault, as the robot may
  be off. Check the address, that the port is the link's and not the API's, and that it is published.
- A robot that is off is tried again and again, at least every 4 s. That it is off, or comes and goes, is
  no fault. A `listen` address that is not there, as Wi-Fi is down, is tried again every 30 s or sooner.
- The API's port, 7447, is another one, and `ZENOH_CONFIG` does not change a link. In a container, publish the
  link's port too: `ports: ["7447:7447", "7450:7450"]`, with `/udp` after it for `udp/`.
- On a network too slow for a frame each `every`, `tcp/` keeps the frames waiting, and values arrive
  with their true age, older and older. Say less often, or use `udp/`.
- Nothing is encrypted. Who reaches the port once can speak as any robot, and can silence one until it
  starts again. Use it on a network you trust.

#### Robots in HoloOcean

The type `holoocean` of `plugins/holoocean`, not in the image, joins the vehicles of one HoloOcean world by
sound. Its settings and what a frame has room for: `plugins/holoocean/README.md`.

To write one: `docs/site/guide/link.rst`.

## Plugging in another platform

A platform is the Ios that run: one that declares `uuv::platform()` or `marine::platform()`, or several small ones that
each declare a service. An Io is an input, an output or both.

| | Simulator | HoloOcean adapter | Hardware |
| --- | --- | --- | --- |
| Time | The tick's time | Wall clock. HoloOcean is held to real time | Wall clock |
| Telemetry | Pushed in `send` | Pushed from a thread as sensor data arrives | Same |
| Setpoints | Integrated in `send` | Forwarded in `send` to the agent's controller | Forwarded to the autopilot |
| Settings | Table above | Which agent this Core drives, where the world is | Device addresses |

- **Push each key as soon as the platform tells it.** Do not wait for the platform in the
  constructor. After a restart the Core waits up to 10 s for the keys that the tree it flies reads, and a
  flight with `real_time` waits as long for those of its mission. Then the tree flies all the same, and
  a node that reads a key without a value fails. The links send nothing until it does.
- **Do what is safe for a command that nobody commands**, in `send`: see "What an Io must do while
  nobody commands". A throw there is a fault, and the other Ios still have their `send`.
- **Report what the vehicle always reaches** in `platform.spec`: see "What the vehicle can do". One Io
  pushes the whole of it. Among several small Ios it is the autopilot's, or one of its own.
- **One key, one Io.** The Core's world is the union of the keys of every Io that runs. Two Ios
  that declare the same key stop the Core at startup, so run `sim` or the adapter, not both.
- **A key no Io declares is said at startup**, with the node ports that default to it:
  `warning: no Io declares 'nav.yaw': LocalMoveToWaypoint.vehicle_yaw, GlobalMoveToWaypoint.vehicle_yaw`, and
  so on.
  A mission that leaves such a port unbound does not compile. One that binds it elsewhere flies.
- **Another domain is another header**, outside Forge and the Core. Two plugins that describe a
  type of the same name differently cannot both load, so a shared header is the easy way to agree,
  not the only one. The second to load is refused, and the Core does not start: its log names both
  files and the first field that differs. Libraries directly in the plugin folder load first, then
  those in folders below it, each by path. A domain as something the Core loads and checks is an open
  question: #85.
- **A second vehicle is a second Core**, with its own platform Io and settings (ADR 0002, item
  8). In the simulator each Core has its own ocean. In HoloOcean every Core's adapter names a
  different agent in one shared world.
- **Peers are not platform keys.** A teammate's position arrives as a read-only replica
  through a port, `$peer.scout.nav.geo_position` (ADR 0002), never as a second `nav.position`. Keep vehicle ids out of key names.
- A vehicle with more to offer (a sonar, a second payload) adds its own keys, in an Io of its
  own or in one it has.

## HoloOcean

`plugins/holoocean` is the Io named `holoocean`, and the Python bridge beside HoloOcean that holds
each vehicle's autopilot. How to fly it, its settings and its wire are in its `README.md`.

Its vehicles are a `HoveringAUV`, which can stop and hold, a `SurfaceVessel`, which can stop and
turn on the spot and has no depth, or a `TorpedoAUV`, which steers only while it moves:
see "How the behaviors steer".

A `target` in the bridge's world file is one vessel for every Core in that world. Each vehicle with a
`detector_range` there reports it on `detector.contact`, as the simulator does.
