# ADR 0016: The domain is a header over Forge, and the platform file names the Ios that run

Dec 15 to 18, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

The keys, the simulator and how to plug in a platform are `docs/platform.md`. This is why.

```mermaid
flowchart LR
  forge["Forge<br/>no domain"] --> uuv["plugins/uuv<br/>uuv/platform.hpp"]
  uuv --> ios["Ios: sim, holoocean, small ones"]
  uuv --> nodes["Behaviors"]
```

## The domain

| # | Decision | Why |
| --- | --- | --- |
| 1 | **D** Forge and the Core know no domain. The keys and `Point` are `plugins/uuv/include/uuv/platform.hpp`, target `Poseidon::uuv`, header-only, installed beside the SDK as `PoseidonUuv` | The engine and the API never read them |
| 2 | **D** The domain stays in `plugins/uuv`, not a top-level `domains/`. A plugin may link a header-only domain over Forge | The one way two plugins share a header without Forge holding it |
| 3 | **D** A type is named for its domain, a key for its service: the type `uuv.Point`, the key `nav.position`. C++ has `uuv::Point` | One name to grep, the same in C++, a mission file and the API |
| 4 | **D** Comments in Forge and the Core use made-up names: `example.Point`, `example.position` | They know no domain in what they say either. The configure refuses a name of the domain there, in the tests too |
| 5 | Keys come by service: `nav()`, `autopilot()`, `engineering()`, `payload()`, `comms()`, each with `.telemetry` and `.commands`, and `platform()` for all | A small Io declares its part |
| 6 | A point is a struct, `{north, east, depth}`, and a list is refused | A field has a name, so `[east, north]` cannot be written by mistake. #112 splits it |
| 7 | The frontseat's last word is one telemetry bool, `autopilot.engaged` | The tree can react to an override. Nothing lets it refuse one |
| 8 | A second vehicle is a second Core. Key names carry no vehicle ID | ADR 0002: peers arrive as replicas through ports |
| 9 | The headless track records the key named by `core: { track: nav.position }`, a column per field | The Core app knows no key and no type |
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
| 14 | The simulator steps inside `send`, to the tick's time. No thread, no clock | Deterministic at any speed |
| 15 | The simulator's override is a flat battery: stop, surface, disengage | A real reason for the platform to take over, with no test-only side channel |
| 16 | An area is a center and a radius | Enough for Drift. A polygon waits for the constraints design (#111) |
| 17 | No behavior writes on stop or on success | The last setpoints hold for 1 s, then the failsafes. The next node writes within that second |
| 18 | A behavior's inputs are checked by its ports: a point in real numbers with depth 0 or more, a radius and a speed above zero | No setpoint is built from a NaN, and a typo in a sign does not read as "surface" |
| 19 | Over the target but not at its depth, MoveToWaypoint commands speed 0 and waits | Diving is slower than driving, and circling a point needs a turn radius |
| 20 | Drift comes back to half the radius, not the center | The time spent driving is current over speed wherever it turns round. No extra port |
| 21 | Speed is full only dead ahead and tapers to zero at 45 degrees off the bearing | At full speed a slow-turning vehicle circles a nearby point forever |
| 22 | Loiter steers by range alone: tangent on the circle, leaning in or out in proportion off it | One line, no state, and it brings the vehicle to the circle |
| 23 | The setpoint outputs are ports (`heading_setpoint`, ...) defaulting to the domain's keys | An input and an output cannot share the name `speed` |

What the behaviors leave out: #134.
