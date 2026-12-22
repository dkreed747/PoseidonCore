# ADR 0016: The domain is a header over Forge, and the platform file names the Ios that run

Dec 15 to 18, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

The keys, the simulator and how to plug in a platform are `docs/platform.md`. This is why.

```mermaid
flowchart LR
  forge["Forge<br/>no domain"] --> marine["plugins/marine<br/>every vehicle at sea"]
  marine --> uuv["plugins/uuv<br/>adds depth"]
  uuv --> ios["Ios: sim, holoocean, small ones"]
  uuv --> nodes["Behaviors"]
```

## The domain

| # | Decision | Why |
| --- | --- | --- |
| 1 | **D** Forge and the Core know no domain. The keys and position types are header-only packages over Forge, each installed beside the SDK: `plugins/marine` (`Poseidon::marine`, `PoseidonMarine`) and `plugins/uuv` (`Poseidon::uuv`, `PoseidonUuv`) | The engine and the API never read them |
| 2 | **D** What a surface and an underwater vehicle share is `plugins/marine`: positions, `nav`, `autopilot`, `engineering`, `payload`, `comms`, and `detector` with its `marine.Contact`. `plugins/uuv` is that and what only an underwater vehicle has, depth. No top-level `domains/`. Dec 21, revises "all of it stays in `plugins/uuv`" of Dec 18 | The second agent is a surface vehicle (#104), and the two exchange positions |
| 3 | **D** A type is named for its domain, a key for its service: the type `marine.LocalPosition2D`, the key `nav.position`. C++ has `marine::LocalPosition2D` | One name to grep, the same in C++, a mission file and the API |
| 4 | **D** Comments in Forge and the Core use made-up names: `example.Point`, `example.position` | They know no domain in what they say either. The configure refuses a name of the domain there, in the tests too |
| 5 | Keys come by service: `nav()`, `autopilot()`, `engineering()`, `payload()`, `comms()`, each with `.telemetry` and `.commands`, and `platform()` for all of them. `detector()` is apart, as not every vehicle sees others. `uuv::depth()` is one more, and `uuv::platform()` has it | A small Io declares its part |
| 6 | **D** A position is 2D: `LocalPosition2D {north, east}` in metres, `GeoPosition2D {latitude, longitude}` in degrees. Depth is a number of its own: the keys `nav.depth` and `autopilot.depth`, and the port `depth` beside a behavior's `target` or `center` | A surface vehicle shares the types and has no depth to leave out. The other way, a 3D type built from the 2D one, keeps a waypoint in one value |
| 6a | **D** `nav.position` is local. `nav.geo_position` is the same place on the Earth. The platform's Io sets the local frame's origin (`geo_origin`) and converts, with `marine::to_geo` | Only the platform knows its origin, and two vehicles with different ones still agree on a geo position |
| 6b | A position is a struct, and a list is refused | A field has a name, so `[east, north]` cannot be written by mistake |
| 6c | **D** A behavior that goes to a place is two: `GlobalMoveToWaypoint` takes a latitude and longitude, `LocalMoveToWaypoint` metres. So do Drift and Loiter. Each has one place, which it requires. Dec 22, revises "behaviors use only the local position" of Dec 21 | Most missions are planned in latitude and longitude, and some behaviors are about a place near the vehicle. One behavior with a port for each needed a rule that a mission gives exactly one, in Forge, the compiler and the catalog. A node that converts would cost every waypoint a second node |
| 6d | The two are one class, made with either kind of place. The way to a latitude and longitude is measured from `nav.geo_position`, in every tick | The flat frame's error is gone by the time the vehicle is there, and no key has to say where the origin is |
| 7 | The frontseat's last word is one telemetry bool, `autopilot.engaged` | The tree can react to an override. Nothing lets it refuse one |
| 8 | A second vehicle is a second Core. Key names carry no vehicle ID | ADR 0002: peers arrive as replicas through ports |
| 9 | The headless track records the keys listed by `core: { track: [nav.position, nav.depth] }`, a column per number or bool, named by key and field: `nav.position.north` | The Core app knows no key and no type |
| 10 | At startup the Core warns of each key that node ports default to and no Io declares | A platform that misses a service is told before a mission needs it. The compile still refuses |

## Which Ios run

| # | Decision | Why |
| --- | --- | --- |
| 11 | The platform file is a map of Io name to settings. A file that names an Io runs only the Ios it names. A file that names none, or no file, runs them all | Naming an Io already meant "this is my platform". A mounted adapter beside the prebuilt simulator stopped the Core with "declared twice" |
| 12 | The Core flies with a second registry: every node, the named Ios | The compiler and the engine number the keys from the same registry |
| 13 | Each loaded Io the file leaves out is printed at start: `io holoocean is loaded but does not run`. The catalog still lists it | A mounted adapter the file forgot would fly the simulator in silence |

## The simulator and the behaviors

| # | Decision | Why |
| --- | --- | --- |
| 14 | The simulator steps inside `send`, to the tick's time. No thread, and no clock but for a target with a `starts`, which reads the wall clock once | Deterministic at any speed |
| 15 | The simulator's override is a flat battery: stop, surface, disengage | A real reason for the platform to take over, with no test-only side channel |
| 16 | An area is a center and a radius | Enough for Drift. A polygon waits for the constraints design (#111) |
| 17 | No behavior writes on stop or on success | The last setpoints hold for 1 s while a tree flies, and the next node writes within that second. Without one the Io stops the vehicle (ADR 0009, row 6a) |
| 18 | A behavior's inputs are checked by its ports: a point in real numbers, a depth of 0 or more, a radius and a speed above zero | No setpoint is built from a NaN, and a typo in a sign does not read as "surface" |
| 19 | Over the target but not at its depth, MoveToWaypoint commands speed 0 and waits. A vehicle that needs way on circles through the target | Diving is slower than driving, and not every vehicle dives at rest |
| 20 | Drift drives toward a point half the radius up-current of the center, and stops within half the radius of it | It starts its propeller less often than when it stopped down-current of the center. It saves no energy: the time spent driving is current over speed wherever it turns round |
| 20a | **D** On a vehicle that must move to steer, Drift still stops its propeller inside the area, at depth too. A slightly buoyant torpedo then floats up, and Drift drives it down again once 1 m off. Loiter is what holds a place under water | Devon, 2026-12-22. A Drift that circles under water was built and declined (#252) |
| 21 | Speed is the fastest at which the arc that leaves along the bow still meets the point: turn rate × range / (2 sin off), never below the platform's slowest. Dec 22, replaces a taper to zero at 45 degrees off | At full speed a slow-turning vehicle circles a nearby point forever, and the right taper depends on how fast it turns |
| 21a | A point inside the tightest turning circle: straight on until it is outside, then turn. No state | A turn toward it would circle it forever |
| 21b | What the vehicle can do is telemetry, `autopilot.min_speed` and `autopilot.turn_rate`, which every platform reports. They do not age out | Only the platform knows, and a mission or a behavior that held the numbers would fit one vehicle |
| 21c | The current is telemetry, `nav.current`, and optional. Behaviors correct the heading for it. The setpoint stays a heading, not a course | The nav system estimates it. Every autopilot holds a heading, not every one a course |
| 22 | Loiter steers by range alone: tangent on the circle, leaning in or out in proportion off it | One line, no state, and it brings the vehicle to the circle |
| 23 | The setpoint outputs are ports (`heading_setpoint`, ...) defaulting to the domain's keys | An input and an output cannot share the name `speed` |
| 24 | A surface vehicle gets a second build of the behaviors and the simulator, from the same source without depth (`POSEIDON_SURFACE`), under the same names, in a plugin directory of its own: `lib/poseidon/surface` | On an underwater vehicle a missing depth key and a missing `depth` stay refused with no rule for it. Depth ports that may be absent in one build would fly an underwater vehicle whose depth sensor is not declared |
| 24a | **D** The platform file names the plugin directory: `core: { plugins: surface }`. Dec 22, replaces choosing the vehicle by `POSEIDON_PLUGINS` | One file says which vehicle this is. With the variable forgotten, a surface platform file flew an underwater vehicle |
| 25 | The surface build keeps a `depth` port that must be left out | A saved subtree passes its optional `depth` on, so one file serves both vehicles. A mission that asks a surface vehicle to dive is told, not ignored |
| 26 | `RunPayload` is a plugin of its own beside the others, over `Poseidon::marine`, and the same file is in both plugin directories | It knows no depth, so there is nothing to build twice |
| 27 | `RunPayload` fails when the payload has been off for `within` seconds at any time, not only at its start. One that reports nothing counts as off | A payload that dies half way through a survey is as missing as one that never came on, and one may be silent until it has power |
| 28 | `BatteryAboveReserve` and `InsideDepthBand` are plugins of their own in `plugins/behaviors`, not in `plugins/uuv` as ADR 0006, row 8, has it. The type `uuv.DepthBand` is in the domain | `plugins/uuv` has headers only. The battery is every vehicle's, so its one build is in both plugin directories. Depth is an underwater vehicle's alone |
| 29 | A depth band is one port, a struct with two optional ends, not two ports | A port's check sees one value, so only this way is a band that is upside down refused before the mission flies |

What the behaviors leave out: a speed chosen to arrive at a time or for least energy (#220).
