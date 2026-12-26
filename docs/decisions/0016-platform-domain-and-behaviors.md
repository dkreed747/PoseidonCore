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
| 5 | Keys come by service: `spec()`, `nav()`, `autopilot()`, `engineering()`, `payload()`, `comms()`, each with `.telemetry` and `.commands`, and `platform()` for all of them. `detector()` is apart, as a camera or a sonar may have an Io of its own, and two Ios cannot declare one key. A robot that only reads the contacts of others declares it too. Dec 24, replaces "as not every vehicle sees others" (#530). `uuv::depth()` is one more, and `uuv::platform()` has it | A small Io declares its part |
| 6 | **D** A position is 2D: `LocalPosition2D {north, east}` in metres, `GeoPosition2D {latitude, longitude}` in degrees. Depth is a number of its own: the keys `nav.depth` and `autopilot.depth`, and the port `level` beside a behavior's `target` or `center` | A surface vehicle shares the types and has no depth to leave out. The other way, a 3D type built from the 2D one, keeps a waypoint in one value |
| 6a | **D** `nav.position` is local. `nav.geo_position` is the same place on the Earth. The platform's Io sets the local frame's origin (`geo_origin`) and converts, with `marine::to_geo` | Only the platform knows its origin, and two vehicles with different ones still agree on a geo position |
| 6a1 | **D** A yaw and a course are radians, clockwise from true north, in missions, keys and plugins. Dec 22, replaces degrees true. The keys have new names, `nav.yaw` and `autopilot.yaw`, and so have the settings `yaw` and `yaw_rate` | How Devon plans missions. A float has no unit, so under the old name an old plugin or platform file would be misread. Under a new one it is refused |
| 6b | A position is a struct, and a list is refused | A field has a name, so `[east, north]` cannot be written by mistake |
| 6c | **D** A behavior that goes to a place is two: `GlobalMoveToWaypoint` takes a latitude and longitude, `LocalMoveToWaypoint` metres. So do Drift and Loiter. Each has one place, which it requires. Dec 22, revises "behaviors use only the local position" of Dec 21 | Most missions are planned in latitude and longitude, and some behaviors are about a place near the vehicle. One behavior with a port for each needed a rule that a mission gives exactly one, in Forge, the compiler and the catalog. A node that converts would cost every waypoint a second node |
| 6d | The two are one class, made with either kind of place. The way to a latitude and longitude is measured from `nav.geo_position`, in every tick | The flat frame's error is gone by the time the vehicle is there, and no key has to say where the origin is |
| 6e | A latitude or longitude is not a number by default, so one left out is refused by name (ADR 0011, row 7a). Metres left out are 0 | `{ latitude: 41.5 }` flew toward longitude 0. In metres 0 is the origin, and `target: {}` means that. |
| 6f | **D** `level` is one required port, a `marine.Level` with a `depth` or an `altitude` above the seabed, exactly one. Dec 23, replaces the port `depth`: every `depth: 5` became `level: { depth: 5 }` (#325) | A port's check sees one value, so a missing or a doubled one is refused before the flight, with nothing new in Forge. Tried first: two optional ports `depth` and `altitude`. They needed a rule across ports in Forge, or a forgotten depth failed only in flight. The cost: a key is a whole port, so a float can no longer set a depth. `level: $nav.depth` and `{ depth: $down }` are refused, and a subtree's own depth input becomes a `marine.Level` |
| 6f1 | An altitude is flown as a depth, `nav.depth + nav.altitude - altitude`, anew in every tick. There is no `autopilot.altitude` | Every autopilot takes a depth. One that follows the bottom by itself can have the key when a vehicle needs it |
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
| 16 | An area is a center and a radius | Enough for Drift and for a fence. A polygon waits for a mission that needs one, and is then a type of its own |
| 16a | A fence is data in a mission: a `marine.GeoCircle` or a `marine.LocalCircle`, and a check that holds on one side of it (#402). What the vehicle does at the edge is the tree's: a `Fallback` turns it round. The types say nothing of a fence, so that a behavior can take the same area | **D** for a fence as data that turns the vehicle round. It replaces a keep-out area added in flight that flies the fallback tree (#164) |
| 16b | Staying in and keeping out are two checks, `InsideArea` and `OutsideArea`, not one under an `Inverter` | A check fails when nobody reports where the vehicle is. Under an `Inverter` that reads as "outside" |
| 16c | They come as `Global` and `Local`, as in row 6c. The distance is measured from the area's center | So the edge stays where it is as the vehicle moves. In a flat frame it is up to some 10 m off for a radius of 10 km |
| 16d | A center left out is refused, in metres too, unlike a `target` (row 6e). `center: {}` is the origin | `{ radius: 40 }` would fence the origin in silence |
| 17 | No behavior writes on stop or on success | After a success the last setpoints hold for 1 s while a tree flies, and the next node writes within that second. Without one the Io stops the vehicle (ADR 0009, row 6a). The setpoints of a behavior that is stopped end at once (ADR 0009, row 10f) |
| 18 | A behavior's inputs are checked by its ports: a point in real numbers, a depth of 0 or more, a radius and a speed above zero | No setpoint is built from a NaN, and a typo in a sign does not read as "surface" |
| 19 | Over the target but not at its depth, MoveToWaypoint commands speed 0 and waits. A vehicle that needs way on circles through the target | Diving is slower than driving, and not every vehicle dives at rest |
| 19a | With a `yaw`, MoveToWaypoint lets go at half its radius and turns on the spot. Out of the radius before it faces that way, it drives back, as often as it takes, with one fault in a run | Letting go at the edge left a current no way to go: it was out again at once. Failing the second time was tried. It ended legs that a third try finishes, as in a current of 0.2 m/s, and took a target that a live edit had moved for a current |
| 19b | It does not steer up-current to make up for the drift while it turns | Holding a place against a current is the platform's. A wider `radius` is the mission's way to give the turn time |
| 20 | Drift drives toward a point half the radius up-current of the center, and stops within half the radius of it | It starts its propeller less often than when it stopped down-current of the center. It saves no energy: the time spent driving is current over speed wherever it turns round |
| 20a | **D** On a vehicle that must move to steer, Drift still stops its propeller inside the area, at depth too. A slightly buoyant torpedo then floats up, and Drift drives it down again once 1 m off. Loiter is what holds a place under water | Devon, 2026-12-22. A Drift that circles under water was built and declined (#252) |
| 21 | Speed is the fastest at which the arc that leaves along the bow still meets the point: turn rate × range / (2 sin off), never below the platform's slowest. Dec 22, replaces a taper to zero at 45 degrees off | At full speed a slow-turning vehicle circles a nearby point forever, and the right taper depends on how fast it turns |
| 21a | A point inside the tightest turning circle: straight on until it is outside, then turn. No state | A turn toward it would circle it forever |
| 21b | **D** What the vehicle is and can do is one telemetry key, `platform.spec`, a `marine.PlatformSpec`: its type, slowest and top speed, yaw rate and depth limit. It does not age out. Dec 22, replaces `autopilot.min_speed` and `autopilot.turn_rate` | Only the platform knows, and a mission or a behavior that held the numbers would fit one vehicle. One value also tells another robot all of it (#52) |
| 21b1 | A depth below `max_depth` fails the behavior before its first setpoint. It is not refused with the mission | The compiler checks literals and knows no value of a key |
| 21b2 | A `speed` above `max_speed` is flown at `max_speed`, with one fault in a run | A mission written for a faster vehicle still flies, and the operator is told. The compiler cannot refuse it, as in row 21b1 |
| 21b3 | The specification is a closed struct. A field is added with its first reader, and then robots of one team are built anew | Every type that robots share is so: another field makes another type. The robots of one team are built from one checkout |
| 21c | The current is telemetry, `nav.current`, and optional. Behaviors correct the yaw for it. The setpoint stays a yaw, not a course | The nav system estimates it. Every autopilot holds a yaw, not every one a course |
| 22 | Loiter steers by range alone: tangent on the circle, leaning in or out in proportion off it | One line, no state, and it brings the vehicle to the circle |
| 23 | The setpoint outputs are ports (`yaw_setpoint`, ...) defaulting to the domain's keys | An input and an output cannot share the name `speed` |
| 24 | A surface vehicle gets a second build of the behaviors and the simulator, from the same source without depth (`POSEIDON_SURFACE`), under the same names, in a plugin directory of its own: `lib/poseidon/surface` | On an underwater vehicle a missing depth key and a missing `level` stay refused with no rule for it. Depth ports that may be absent in one build would fly an underwater vehicle whose depth sensor is not declared |
| 24a | **D** The platform file names the plugin directory: `core: { plugins: surface }`. Dec 22, replaces choosing the vehicle by `POSEIDON_PLUGINS` | One file says which vehicle this is. With the variable forgotten, a surface platform file flew an underwater vehicle |
| 25 | The surface build keeps a `level` port that must be left out | A saved subtree passes its optional `level` on, so one file serves both vehicles. A mission that asks a surface vehicle to dive is told, not ignored |
| 26 | `RunPayload` is a plugin of its own beside the others, over `Poseidon::marine`, and the same file is in both plugin directories | It knows no depth, so there is nothing to build twice |
| 27 | `RunPayload` fails when the payload has been off for `within` seconds at any time, not only at its start. One that reports nothing counts as off | A payload that dies half way through a survey is as missing as one that never came on, and one may be silent until it has power |
| 28 | `BatteryAboveReserve` and `InsideDepthBand` are plugins of their own in `plugins/behaviors`, not in `plugins/uuv` as an earlier ADR 0006 had it. The type `uuv.DepthBand` is in the domain | `plugins/uuv` has headers only. The battery is every vehicle's, so its one build is in both plugin directories. Depth is an underwater vehicle's alone |
| 28a | `PlatformReady` and `BatteryAboveReserve` stay beside the guards of ADR 0009, row 21a (#454) | They are conditions, so an `Inverter`, a `Retry` or a `Parallel` can use one with no child to run. `BatteryAboveReserve` also refuses a battery reported in percent, which is above any limit until it is flat |
| 29 | A depth band is one port, a struct with two optional ends, not two ports | A port's check sees one value, so only this way is a band that is upside down refused before the mission flies |
| 30 | A chase is two nodes: `TagContact` works out where the contact is and says when it is tagged, and a `GlobalMoveToWaypoint` drives there (#172). The other way was one behavior that steers | The steering is already there, for a vehicle that turns on the spot and one that must move. And one build serves both kinds of vehicle, as `TagContact` knows no depth. The tag is not a condition of its own: it would have to keep the last report and move it on by itself too |
| 30a | It drives to where the contact is now, not to where the two would meet | The target turns every 10 s, so a lead is a guess. All 108 simulated chases tagged it without one |

What the behaviors leave out: a speed chosen to arrive at a time or for least energy (#220).

## Small calls, confirmed by Devon on Dec 22, 2026

**D**, each one.

### How a vehicle drives

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | An upper limit on speed | The platform reports what it can do in one shared key, `platform.spec`: the vehicle's type, its slowest and top speed, its turn rate and its depth limit. Behaviors never plan above the top speed, and other robots can read it. It replaced two keys (row 21b). Between robots: #52 | No limit but the platform's own clamp, as built until then: a behavior that asks for more corrects too little for the current. Or a query service in the Core, a second way to read what a key holds |
| S2 | A current too strong for a behavior's speed | One fault in a run, and the behavior drives on into it: a tide turns, and the fallback tree would meet the same current. It is the rule of the behaviors shipped here, not of the Core: another behavior may know better, and an author may put a guard in the tree | It fails at once |
| S3 | A turn by a vehicle that can turn on the spot | It swings round without stopping, as wide as its speed makes it: 9 m at 1.5 m/s and 10 degrees/s. It slows down only for a near point | It stops and turns on the spot, which stays on the line and spends the time standing |
| S4 | How near a depth counts as there | Within 1 m, or `radius` if that is less. No port for it | A `depth_tolerance` port |
| S5 | A `Loiter` circle tighter than the vehicle can turn | It fails, with a fault that has both numbers | It flies the tightest circle it can |
| S6 | A platform that does not know the current | Leaves `nav.current` out, and behaviors take still water without a word | Every platform must report one, 0 if it cannot tell |
| S7 | A behavior's `level` left out, underwater | Refused: `port 'level' is required`. A dive or a surfacing is always written | 0, the surface, which brings a submerged vehicle up without a word, or the depth it has, which needs state in each behavior |
| S8 | Who owns the 1 s age of a command | The domain (`marine::kMaxAge`) | Each Io chooses, and a behavior does not know how often it must write |
| S9 | What `sim` and `holoocean` do when only some of their commands are commanded | Each is safe on its own: a yaw without a speed turns a vehicle that can turn on the spot, a speed without a depth drives at the surface | One command missing makes the whole vehicle stop |
| S10 | A setpoint that is not a number | Counts as not commanded, so a depth of `nan` surfaces. Both Ios | Hold the depth the vehicle has |
| S11 | A command written in the last tick of a mission | Sent once, in that tick | Never sent, as nothing flies after it. A drop as the last step of a mission would be lost |

### Payloads and guards

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S12 | A payload that fails on a survey leg | The leg fails, and so the mission: `failures: 1`. A `Retry` around `RunPayload` tries the payload again first | The leg goes on without it, and a fault says so |
| S13 | How long a payload may be off | 5 s, the port `within` of `RunPayload` | Each Io says how long its payload takes |
| S14 | `BatteryAboveReserve` without a `reserve` | Refused | 0, as in `PlatformReady`: a guard that says nothing until the battery is flat |
| S15 | A depth band with neither end | Refused | It always holds, and guards nothing |
| S16 | A depth band with an end above the surface, such as `deepest: -20` | Refused, for depth is positive down | Taken, and the mission fails at once |
| S17 | A depth band whose ends are equal | Refused, as one upside down is | Taken, and no vehicle holds it |
| S18 | At an end of the depth band, and at the reserve | The band holds. The reserve is breached, as in `PlatformReady` | The vehicle must be deeper than `shallowest` and shallower than `deepest` |

### The platform file and the track

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S19 | What `plugins` in the platform file may be | The name of a directory beside the default one, so one file serves the image and a build tree | A path, which loads libraries from anywhere and differs between the two |
| S20 | `plugins` in the platform file and `POSEIDON_PLUGINS` both given | The variable says where the default directory is, the file which one beside it is loaded. The Core prints it | Refuse to start when they differ |
| S21 | `geo_origin` left out | No `nav.geo_position`, and a node that reads it fails | Latitude 0, longitude 0, which reads as a real place |
| S22 | Local to geo | A flat frame on the WGS 84 ellipsoid: about 9 m off at 10 km from an origin at 45 degrees | A geodesy library in the toolchain image, once a mission is longer |
| S23 | Track cells | Int, float and bool, which is 0 or 1, also inside nested structs, and an optional one, whose cell is empty while it holds nothing. The optional goes beyond what Devon confirmed, which refused one at startup: a contact's course became optional (S26), and could no longer be recorded. A string or a list is refused at startup | Write any value as text and leave CSV quoting to the reader |
| S24 | A tracked key without a value, or past its max age | Empty cells, in a row for every tick: what a node could read then | Start the rows when every key has a value, and keep the last value for good |
| S25 | Track without the `track` setting | Time and behavior only, and the Core says so | Refuse to fly |

### Detectors and the simulator

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S26 | A contact's course and speed | Optional, so a vessel seen once does not read as lying still | Always there: a detector that does not know them reports 0 |
| S27 | A contact's `id` | A number of the reporter's own, 32 bits. Two scouts may number one ship differently, and the reader decides whether two reports are one | A UUID: 16 bytes, more than half of a 32-byte acoustic frame, and two scouts still cannot agree on it |
| S28 | When a contact was seen | Not in `marine.Contact`, though #170 lists it. The key has an age, and a link's frame carries it. A node may not read a wall clock to compare with, two robots' clocks can disagree, and with it a contact would not fit a 32-byte acoustic frame | A `seen` in wall time |
| S29 | How many contacts a detector reports | One, the nearest: `detector.contact` is a `marine.Contact`, which a port takes as it is | A list of all in sight, which every reader has to pick from |
| S30 | Noise on a detector's report | None, and no setting for it. A behavior that needs noise to be proven is the time to add it | A setting, metres of error drawn from the target's seed |
| S31 | The simulated target's clock | The computers' wall clock when the target has a `starts`, else the Core's own time | Wall time always, and then no flight repeats |
| S32 | The simulator's `current` | `[north, east]`, a list of two | A `marine.Velocity2D`, the type of `nav.current`, which changes every platform file |
| S33 | How a scout stays with a contact, in `demo/scout-and-tag/` | `TagContact` that is never done, beside a `GlobalMoveToWaypoint` with a `radius` of 5 m at 1.5 m/s. In 20 simulated flights it lost sight once, for 0.7 s | First a `radius` of 10 m at 3 m/s: the scout stopped, fell back, and turned so wide to catch up that it lost sight in 14 of 20, for up to 15 s. A behavior of its own to follow with: none is needed yet |
