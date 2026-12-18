# Build log

Decisions and pain points from the rapid prototype, newest first. Each is open for review.

## 2026-12-18 A position is a `uuv.Point` (#106)

| Decision | Why | Said before |
| --- | --- | --- |
| The type `nav.Point` is `uuv.Point`. The keys keep their names: `nav.position` | Devon: one name to grep, the same in C++ (`uuv::Point`), a mission file and the API. A type is named for its domain, a key for its service | The type kept its name when it left Forge |
| A mission file or a saved tree that says `nav.Point` is refused (`needs a type, which 'nav.Point' is not`), and so must be edited. A plugin built on the old header must be rebuilt | Nothing is deployed, so no second spelling to keep | |
| No Forge ABI bump | Forge did not change. An old behavior on a new Io does not compile: `is a nav.Point but key 'nav.position' is a uuv.Point` | |
| The domain stays in `plugins/uuv` | Devon's call | A default taken in #84 |
| Comments in Forge and the Core use made-up names: `example.Point`, `example.position`, `{ x: 10, y: 5 }` | Forge and the Core know no domain, in what they say too | 13 comments named `nav.` keys and types |

**Not built**

| Left out | Why |
| --- | --- |
| A check that keeps domain names out of `libs/` and `apps/*/src` | #110. The tests there fly stub platforms with keys such as `nav.pos`, so it needs their rename first |

## 2026-12-17 The platform profile leaves Forge (#84)

```mermaid
flowchart LR
  forge["Forge<br/>no domain"] --> uuv["plugins/uuv<br/>uuv/platform.hpp"]
  uuv --> ios["Ios: sim, holoocean, small ones"]
  uuv --> nodes["Behaviors"]
```

**Decisions**

| Decision | Why | Said before |
| --- | --- | --- |
| `platform.hpp` is gone from Forge. The keys and `Point` are `plugins/uuv/include/uuv/platform.hpp`, target `Poseidon::uuv`, header-only, installed beside the SDK as `PoseidonUuv` | Devon: domain knowledge does not belong in Forge or the Core. The engine and the API never read it | The profile is two functions in a Forge header |
| The C++ names are `uuv::Point` and `uuv::nav()`. The type and key names are unchanged: `nav.Point`, `nav.position` | No mission file, wire message or built plugin changes. No Forge ABI bump | `poseidon::nav::Point` |
| Keys come by service: `nav()`, `autopilot()`, `engineering()`, `payload()`, `comms()`, each with `.telemetry` and `.commands`, and `platform()` for all | A small Io declares its part. `sim` and `holoocean` still declare the whole | `platform_telemetry()`, `platform_commands()` |
| A plugin may link a header-only domain over Forge | The one way two plugins share a header without Forge holding it | A plugin links only Forge |
| The headless track records the key named by `core: { track: nav.position }`, a column per field | The Core app read `nav.position` as a `nav::Point`. Now it knows no key and no type | Columns were fixed: north, east, depth |
| At startup the Core warns of each key that node ports default to and no Io declares, one line a key | A platform that misses a service is said before a mission needs it. The mission compile still refuses | Only the compile said so |

**Defaults taken, for Devon to confirm**

| Question | Taken | The other way |
| --- | --- | --- |
| Where the domain lives | `plugins/uuv`, an "honorary plugin": same package shape, nothing the Core loads | A new top-level `domains/` |
| Who owns the 1 s age and the failsafes | The domain (`uuv::kMaxAge`, in each `command`). Behaviors rely on "stop writing and the vehicle stops" | Each Io chooses, and behaviors cannot rely on it |
| Track cells | Int and float only. A bool, a string or a nested struct is refused at startup | Write any value as text and leave CSV quoting to the reader |
| Track without the setting | Time and behavior only, a row per tick, and the Core says so | Refuse to fly without `track` |

**Not built**

| Left out | Where it went |
| --- | --- |
| A domain the Core loads, versions and checks coverage against | Spike #85 |

## 2026-12-16 A position is a `nav.Point` (build order 3, part 5 of 5: #79, closes #29)

```yaml
# before                              # now
ports: { target: [60, 40, 5] }        ports: { target: { north: 60, east: 40, depth: 5 } }
```

```cpp
In<nav::Point> target_{this, "target", "Where to go, metres north, east and down", place};  // target_(ctx).north
```

**Decisions**

| Decision | Why | Said before |
| --- | --- | --- |
| `nav::Point{north, east, depth}` is declared in `platform.hpp`, beside the profile that uses it | `nav.position` and every behavior's point are one type. A plugin gets it with Forge, with no library to link | ADR 0004: `nav.position` as a struct |
| `nav.position`, `target`, `center` and the sim's `start` are a `nav.Point`. A list is refused: `port 'target' holds a list, not the nav.Point wanted: its fields are north, east, depth` | A field has a name, so `[east, north]` cannot be written by mistake. No second spelling to keep | They were `list<float>` |
| The `Vec` alias is gone from `value.hpp` | Nothing is a bare vector of three any more. A list of floats is `std::vector<double>` | PR 25 kept it for this part |
| Forge ABI 8 | A plugin built before reads `nav.position` as a list and would fail on its first tick | |

**Defaults taken overnight, for Devon to confirm**

| Question | Taken | The other way |
| --- | --- | --- |
| A point's field left out | 0, the type's default: `target: { north: 60 }` is on the surface, due north. `target: {}` is the origin and passes "is required" | Refuse a point not written in full. Needs the "required" marker that ADR 0004 left out |
| `set demo 4 'target={north: 70}'` on a node that has a target | East and depth go to 0, as part 4 has it, and the help says so | Merge into what the node has now. Devon decides |
| The sim's `current` | Stays `[north, east]`, a list of two | A `nav.Velocity` type, when a second thing needs one |
| The HoloOcean bridge's JSON | `"start": [north, east, depth]` stays a list | The bridge is Python and reads no Forge type. A second reader of type descriptions for one field |

**Not built yet**

| Missing | Until then |
| --- | --- |
| A point checked field by field in a refusal | `port 'target' must be a point in real numbers` does not say which field is `nan` |
| `set` and `insert` echo the node as `tree` prints it | `set demo 4 'target={north: 70}'` answers only the revision while a live vehicle turns for east 0 at the surface |
| A plugin that declares `nav.Point` again is told Forge owns it | It reads "registered by another plugin" |
| `Area`, `Waypoint` and the other shared types of ADR 0006 | They come with the guard tree, build order 8 |

## 2026-12-16 The CLI reads and writes every type (build order 3, part 4 of 5: #78)

```console
$ poseidon types
struct example.Band
  low float = 0.0
  high float = 0.0
$ poseidon insert demo 3 end Within value=1 'band={high: 2}'
demo is at revision 2, new node 12
$ poseidon tree demo
   12 Within band={low: 0.0, high: 2.0} value=1.0
```

**Decisions**

| Decision | Why | Said before |
| --- | --- | --- |
| A binding is written as a mission file writes it, `$key`, `~` and `$$` too, and read by `binding_from_yaml` in `core_yaml` | One spelling to learn, one reader. The CLI had a parser of its own for five shapes | Part 2 |
| `tree` prints a value with `to_text`: `[30.0, 20.0, 5.0]`, and `set` takes it back | Same. It was `[30,20,5]` | |
| The CLI fits a value to its port's type before it sends it, with the catalog (`catalog/types`, `catalog/nodes`) | The wire has no field names, so the sender must know the type. A mistake is told without a round trip, in `coerce`'s words | Part 3 |
| `libs/triton` reads `TypeDescriptor`s back into a `TypeTable` | Any C++ client needs it. A type whose field names one the reply lacks is left out | |

**Defaults taken overnight, for Devon to confirm**

| Question | Taken | The other way |
| --- | --- | --- |
| A string that reads as a number | Quoted, as in a file: `label='"5"'`. The refusal says so | Guess from the port's type |
| A struct written in part | The fields left out take the type's defaults, as in a file: `set demo 4 'to={north: 70}'` puts east and depth at 0. The help says so | Merge into what the node has now, which a file cannot mean |
| `nan` and `inf` | `.nan` and `.inf`, as YAML has them. `nan` is a string | Read both spellings |
| The CLI links `core_yaml` and yaml-cpp | No second literal parser | A client free of the Core's libraries |

**Not built yet**

| Missing | Until then |
| --- | --- |
| The catalog kept between runs, checked by `type_table_hash` | Every `tree`, `set` and `insert` asks for it: two requests more |
| A port's default in `nodes` | `speed` alone sets a default the operator cannot look up |
| An enum printed bare | `tree` and `types` print `gait="Survey"`, as `to_text` does. Both spellings read back |
| A list item named as one | A refusal says `port 'gaits' field '[1]'` |

## 2026-12-16 The wire carries every type (build order 3, part 3 of 5: #29, #37)

```mermaid
flowchart LR
  reg["Registry::types()<br/>every struct and enum"] -->|"catalog/types"| table["TypeDescriptor<br/>fields, defaults, hash"]
  reg -->|"catalog/identity"| hash["type_table_hash"]
  client["Client"] -->|"Value: fields in order,<br/>enum by place"| read["from_wire(value, port's type)<br/>fields by name, symbol"]
  read -->|"compile: coerce"| draft["Draft"]
  draft -->|"coerce, to_wire"| client
  table --> client
```

**Decisions**

| Decision | Why | Said before |
| --- | --- | --- |
| A value on the wire has no field names and no symbols: a struct is its fields in order, an enum its place. The port's type reads it | The interface document, decision 3 | ICD: compact and schema-relative |
| `libs/triton` has `to_wire` and `from_wire`, and links Forge | The Core and a client must mean the same by a value. One place, as `coerce` is for a file | Triton was protoc's code only |
| The Core reads a wire value into what a file would hold, and the compiler fits it | A wire literal and a file literal are refused in the same words | Part 2 |
| `tree/get` sends a literal as its port holds it: every field, defaults filled | A client needs no defaults to show a value | |
| `catalog/types` lists structs and enums in name order, each with its hash. Identity carries the hash of the table | A client that kept the catalog asks only for identity | #37 |
| Schema revision 4. Forge ABI 7 | New fields and an operation. `type_hash` returns 64 bits | |

**Defaults taken overnight, for Devon to confirm**

| Question | Taken | The other way |
| --- | --- | --- |
| Time and duration on the wire | Nanoseconds, `time_ns` and `duration_ns`, as `Value` holds them: nothing is lost in a round trip. A time is then a 9 or 10 byte varint | The ICD's milliseconds, about 6 bytes, which would round a typed value. Matters on an acoustic link |
| Text forms | An enum, a time, a duration and an id also take a `string_value`, as a file writes them: the wire and a file are read by one `coerce` | The ICD's ordinal and number only, refused otherwise |
| Fields the ICD lacks | `TypeDescriptor.hash` and `FieldSpec.default_value`. A client checks one type, and shows a default, without Forge | Neither: a client hashes and guesses |
| Hash size | 64 bits (FNV-1a), `fixed64` on the wire. The reviewer of part 1 called it free before the hash was sent anywhere. 4 bytes more wherever it repeats | The ICD's `fixed32`: a clash among a few thousand types is likelier |
| A struct field sent as nothing | Its default, unless it is an optional: then it is nothing. Fields left off the end take their defaults | Refuse a short struct, so every client must send every field |
| A literal for a port no node has | It cannot be read without a type. It is held as nothing, and the compiler says "no port" or "unknown node type" | A refusal of its own at the API |
| The CLI | Next PR. It still sends and prints the old five shapes, which the Core reads as before | One PR over 1000 lines |

**Not built yet**

| Missing | Until then |
| --- | --- |
| `poseidon types`, struct literals in `set` and `insert` (part 4) | The CLI prints a struct literal as nothing, and cannot write one |
| A port's default and range in `catalog/nodes` | A client reads the node's description |
| `set`, `map`, `expected` (#39, #40) | Their numbers stay reserved |
| A size cap on a request before it is parsed (#80) | A request of tens of megabytes stalls the tick until the watchdog ends the Core |

## 2026-12-16 A mission file writes any type (build order 3, part 2 of 4: #38)

```yaml
blackboard: { home: nav.Point, legs: list<survey.Plan> }   # types by the catalog's names
root:
  type: Survey
  ports:
    plan:
      route: [{ north: 60, east: 40 }, { depth: 5 }]   # fields left out take their C++ default
      gait: Survey                                     # an enum's symbol
      dwell: 90s
      start: 2026-12-16T05:19:17Z
```

```mermaid
flowchart LR
  file["Mission file<br/>maps, lists, scalars"] -->|"from_yaml: as written"| def["TreeDef<br/>untyped literals"]
  cpp["T{}<br/>the C++ defaults"] -->|"type_of&lt;T&gt;()"| type["Type<br/>fields, types, defaults"]
  def -->|"compile: coerce(value, type)"| full["Every field, typed, or<br/>port 'plan' field 'route[1].north' holds a string, ..."]
  type --> full
  type -->|"type_name / type_from_name"| names["nav.Point, list&lt;nav.Point&gt;<br/>in interface and blackboard"]
```

**Decisions**

| Decision | Why | Said before |
| --- | --- | --- |
| The reader knows no types. A map is a struct's fields, a list is a list, and the port's type reads them at compile | One place where a value meets a type (`coerce`), so a file, a default and the wire are refused in the same words | ADR 0004: struct literals as maps |
| A type is named as the catalog prints it: `optional<T>`, `list<T>`, `namespace.Name` | One spelling to learn. `from_yaml(text, registry.types())` looks a struct up | Type names in interfaces |
| `vec` is no longer a type name. Write `list<float>` | ADR 0004 call 5 | `vec` goes |
| An id, a time and a duration are written as their text, and read back by the port's type | Issue #38. A reader without types cannot tell `90s` from a string, and need not | |
| `~` inside a list or a map is nothing, for an optional. A `$key` there is refused | A key binds a whole port. Binding one field is left open, not half built | |
| A whole number is decimal: `010` is ten and `0x10` is no number | A list item was read as a float before and as yaml-cpp's int now, so `[010, 020, 5]` would have flown to (8, 16, 5). Closes the octal trap for scalars too | Log, feature 4 |
| Forge ABI 6 | `type_from_name` takes the type table, and it is exported | |
| A value more than 100 deep, or a type name more than 16 wrappers deep, is refused | Both are walked by recursion, and a file must not be able to run the stack out | |

**Defaults taken overnight, for Devon to confirm**

| Question | Taken | The other way |
| --- | --- | --- |
| File format number | Stays `poseidon: 1`. Only `vec` stops reading, with a refusal that lists the type names | `poseidon: 2`, which refuses every older file |
| A literal after a round trip | `to_yaml` writes a typed id, time or duration as text, and it reads back as a string until compile | Tags in the file (`!duration 90s`) |
| Positions | Still `list<float>` here. `nav.position` and the behaviors' points become `nav.Point` in part 4, after the wire can carry a struct (part 3) | Change them here and break `poseidon set target=...` until part 3 |

**Not built yet**

| Missing | Until then |
| --- | --- |
| A struct or an enum over the API and in the CLI (#29, part 3) | The wire carries the old five kinds |
| `nav.position` as a struct, `Vec` gone from C++ (part 4) | A position is `[north, east, depth]` |
| A `$key` for one field of a struct | Bind the whole port |
| A line number in a compile refusal. Every struct mistake is one | It names `node 7 (Hold)` and the field's path |
| The merge key `<<: *home`, and tags such as `!duration 90s` | `<<` reads as a field named `<<`. A tag is ignored |
| A struct's field names for a mission author | A refusal lists them, until the catalog has types (part 3) |
| A platform file's setting can be a map or a nested list, as a port literal can | The Io that takes it refuses what does not fit |

## 2026-12-16 Field defaults, type hash, text forms (build order 3, part 1 of 4: #36, #37)

```cpp
struct Waypoint { Point at; double radius = 5; };
POSEIDON_STRUCT(Waypoint, "nav.Waypoint", at, radius)
```

**Decisions**

| Decision | Why | Said before |
| --- | --- | --- |
| A struct's `Type` carries a default per field: what `T{}` holds | Devon: authoring feels like plain C++. Nothing more to write | Issue #36 |
| `coerce` fills a field a value leaves out, any field | No "required" marker for now (Devon). A node that needs a field checks it | A missing field was a refusal |
| A nested struct left out is the outer struct's default for it. One given in part is filled from its own type | As `Waypoint{.at = {.north = 5}}` reads in C++ | |
| A literal replaces a port's default whole: `band: { low: -5 }` on a port that defaults to 0 to 1 has `high` 0, the struct's | A port's default is one value, not a second set of field defaults | |
| Defaults are part of what a type is: `==`, the registry's one description per name, the hash | Two plugins whose `radius` defaults differ would fly the same file differently | Issue #36 |
| `type_hash` is FNV-1a, 32 bits, over `described(type)`, a text with every nested struct and enum written out | The text is what the registry prints when two plugins disagree. Nothing sends the hash yet: the catalog and the identity carry it in part 3, which closes #37 | ADR 0004 call 6. The ICD has `fixed32` |
| `coerce` returns the value or the reason: `field 'route[2].north' holds a string, not the float wanted` | Promised to two usability reviews. A typo in a field name lists the fields the type has | It returned nothing, and the compiler said `takes a nav.Waypoint` |
| An id, a time and a duration have one text each, and `coerce` reads it where the type asks for one | A file reader knows no types: it reads a string, and the port's type makes it a time | Issue #38 |
| Forge ABI 5 | `Type` grew a member | |

**Defaults taken overnight, for Devon to confirm**

| Question | Taken | The other way |
| --- | --- | --- |
| Duration text | A whole count and a unit: `90s`, `1500ms`, `2h`. Units ns, us, ms, s, min, h. No `1.5s` | Decimals, or ISO 8601 `PT90S` |
| Time text | UTC only, RFC 3339 with `Z`: `2026-12-16T05:19:17.5Z`, from 1677-09-21 to 2262-04-11, which is what a `Time` holds | Offsets such as `+01:00` |
| A bare number for a duration | Refused, and told how: `holds an int, not a duration such as 90s: a whole count and ns, us, ms, s, min or h` | Read as seconds |
| Hash size | 32 bits, as the ICD's `type_table_hash`. It catches a mismatch, it is not a signature | 64 bits |
| How a float default is spelled in what the hash covers | As `std::format` writes the shortest text that reads back: `1e+06`, and `0.10000000149011612` for a `float` of 0.1. Every Core is this C++, so every Core agrees. A client in another language that computes the hash itself must spell floats the same way | Pin a spelling of our own, digit by digit, before a second implementation exists |
| A default that is another each time (`Time made = now()`, a counter) | Described once per plugin, so the plugin agrees with itself. Two plugins that share the struct disagree and the second is refused, with both descriptions | Refuse such a struct, which Forge cannot detect |
| A default that cannot be carried (an enum value its line leaves out) | The plugin is refused at load, naming the field | Carry nothing as the default |
| An optional field with a C++ default (`std::optional<double> error = 0.5`) | Left out it is 0.5, written `~` it is nothing | Left out is always nothing |
| PR split | Four PRs for build order 3: Forge, YAML (#38), Triton (#29), positions as a struct | One PR over 2500 lines |

**Cost, measured** (`clang++ -O2`, the toolchain image, `Waypoint` of a `Point` and a float)

| ns | Before | Now |
| --- | --- | --- |
| `type_of<Waypoint>()`, once per struct port when a node is made | 256 | 296 |
| `coerce` of a literal with fields left out, once at compile | refused | 163 |
| `coerce` of a whole value, the blackboard's check on a write | 328 | 199 |
| `Type ==`, at compile and at load only | 41 | 1193 |

**Not built yet**

| Missing | Until then |
| --- | --- |
| A struct literal in a mission file, type names in an interface, `vec` removed (#38, next PR) | A file still reads only numbers, strings and lists of numbers |
| The type table and every value shape on the wire (#29, the PR after) | The catalog shows the old five kinds |
| A field marked required | Every field has its C++ default. To require one: make it a `std::optional` and refuse nothing in the port's check |
| Naming the one field that differs when two plugins disagree on a type | Both whole descriptions are printed |
| The hash on the wire, and a Core refused at subscribe (#37) | `type_hash` is computed and tested, and nothing sends it. Part 3 puts it in the catalog and the identity |
| A refusal about an item of a list that is itself the port's value | It reads `port 'route' field '[2]' holds ...` |

## 2026-12-16 Two Cores, two vehicles (#46)

`--profile team` starts a second Core beside the first (ADR 0002, v1 change 8). In the simulator
each has an ocean of its own. In HoloOcean they share one world: both flew there at once, one the
demo, while the other's Core was killed, came back and flew its vehicle home.

![The demo mission in the built-in simulator and in HoloOcean](demo-holoocean.png)

| Decision | Why | Instead of |
| --- | --- | --- |
| A second service in the one compose file, behind a profile | One network, one CLI. `up` alone is unchanged | `docker compose -p`, a project for each Core: the Cores could not reach each other later |
| The second Core connects to the first over Zenoh, and clients reach it through the first | No port of its own, no list of Cores in the client's file | A Zenoh router: another container. The cost: with the first Core down, no client reaches the second |
| Each Core has a fallback tree with its own home | Both would come home to one point | One file: a fallback tree takes no arguments yet |
| A HoloOcean vehicle has its Core's name | Core `auv1` flew vehicle `auv0` | |

## 2026-12-16 The demo flies in HoloOcean (#45)

Drive, drift and loiter, unchanged, on the platform layer of `plugins/holoocean/bridge/`.

| Decision | Why | Instead of |
| --- | --- | --- |
| The bridge asks HoloOcean for a stronger current than the one set | Its current pushes far less than its damping holds: a stopped vehicle drifted at 0.004 m/s in a current of 0.27 m/s. Now at 0.26 | Moving the vehicle: that goes around the physics |
| The platform stop is typed at the bridge | It must work when the Core does not, and no Core may undo it | A key or an API call: both go through the Core |
| The adapter waits up to 2 s for the platform before it lets the Core start (#68) | After a restart the fallback tree flies at once. It found no telemetry and failed | Waiting in the Core: the right place, for every Io (#70) |
| The CLI's compose service does not depend on the Core's | `run` replaced a flying Core when `PLATFORM` was not set the same, and the demo flew in the simulator | `--no-deps` in every command |
| `PlatformReady` stays the guard | The platform's own readiness condition needs the guard tree (ADR 0006, build order 8), see #71 | A second condition that reads the same keys |

## 2026-12-16 A HoloOcean vehicle is a platform (#44)

A Core flies a vehicle in HoloOcean. Picture, steps and wire: `plugins/holoocean/README.md`.

| Decision | Why | Instead of |
| --- | --- | --- |
| A Python bridge beside HoloOcean, a C++ Io in the Core, UDP between them | HoloOcean is Python on shared memory, on the GPU machine. The Core is in a container | Python embedded in the plugin: it ties the Core to the GPU machine. HoloOcean in a container: Docker Desktop on this laptop gives it no GPU |
| One text datagram each way with the whole state | A lost one is replaced by the next, restarts need no handshake, no new dependency | Zenoh or Protobuf: a library in the plugin for fourteen fields. TCP: old setpoints queue behind a stall |
| The autopilot and failsafes are in the bridge | They must work when the Core's process is dead | |
| One bridge for all vehicles, each datagram names its own | A second vehicle is one line in the world file and a second Core (ADR 0002) | HoloOcean takes one client per world |
| `HoveringAUV` on its thrusters | It stops, turns on the spot and holds depth, which the behaviors ask for | `TorpedoAUV` must move to steer. HoloOcean's PID goes to points |

## 2026-12-16 Typed port members (ADR 0004, build order 2)

A node's ports were a table written beside the class and read by name each tick. They are now
members of the class, and the table is read off them.

```cpp
class MoveToWaypoint : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const Leg leg = pilot_.leg_to(ctx, target_(ctx));      // read
    ...
  }
 private:
  In<Vec> target_{this, "target", "[north, east, depth], metres", place};   // required, checked
  In<double> radius_{this, "radius", "How close counts as there, metres", 2.0, above_zero};
  Pilot pilot_{this};                                      // a group of ports three behaviors share
};

registry.add<MoveToWaypoint>("MoveToWaypoint", "Drives to a point.");
```

**Decisions**

| Decision | Why | ADR 0004 said |
| --- | --- | --- |
| A port is read as `target_(ctx)` and written as `range_.set(ctx, value)` | The port holds its place and its node, for the port's name in a refusal, which is why a node is not copied or moved. No pointer to the engine to go stale, and a test's fake context works as before. A read is a getter and stays short in maths. A write gets a verb, so `In` and `Out` differ where they are used | The sketch read `*target` |
| A port is its place among the node's ports. `TickContext::input` and `output` take the place | No search by name in a tick, and no name to mistype | Lookups bound once |
| `registry.add<T>(name, description)` makes one `T` and reads its kind and ports | The manifest cannot disagree with the class. A node whose constructor must not run at load keeps a manifest written by hand, and the engine refuses to start a tree when that one lists other ports than the class declares | Manifest derived from the members |
| A node derives from `Action`, `Condition`, `Decorator` or `Composite` | The base says how many children, so the kind is not written twice | |
| `In<std::optional<T>>` may be left unbound, binds to a key of `T`, and reads nothing while the key has no value | Absence is a type (R4) | The same |
| Shared ports are a plain class with a `Node*` constructor, held as a member | A base class would put its ports before the node's own in the catalog | |
| `TickContext::input` and `output` are private, reached only by `In` and `Out` | A node reaches only the ports it declared, each in its direction. A fake context still overrides them | |
| `Action::on_start` runs `on_tick` unless overridden | A leaf can no longer derive from `Node`, and eight actions had written that line | |
| A default is a `T`, as a braced `T` takes it: `In<double> speed{this, "speed", "m/s", 1.0}`. A key is a `Ref`. A check follows either, or stands alone | `"fast"` for a float does not compile, nor `3.7` for an int or `"yes"` for a bool. `1` for a float does, as `double speed{1};` does. No `{}` to hold a place before a check | |
| `Out` takes a `Ref` or nothing | A literal default on an output loaded, and then every tree that used the node was refused | |
| The Core asks a check through `unmet(port, value)` | One place where an empty optional is not asked, and where a check that throws is an answer: `Band.limit: default must be a value its check can read: the check threw` | |
| A constructor that throws under `registry.add<T>` is named: `node 'Sonar' could not be made: no hardware` | The load error gave only the library | |
| Checks stay functions over `Value` | They are also asked of literals before any node exists | The same |
| Forge ABI 4 | Build order 1 merged as ABI 3 with the old port table. A plugin built against that would be read wrongly | Both changes under ABI 3 |
| A refusal inside a struct names the field: `input port 'target' field 'at.north' holds a string, not the float wanted` | Promised to build order 1's usability review | |
| `registry.add<T>` says in a sentence when `T` has no kind, an override missing or no constructor that takes nothing | The compiler's own words pointed into `registry.hpp` | |
| `plugins/example` has a struct port (`Within`, `example.Band`) and a test that runs it in the engine. The README's "Write a plugin" shows it | The template an author copies now shows every part: a struct, a default, a read, a write | |

**Defaults taken overnight, for Devon to confirm** (2026-12-16: "go with recommended defaults and document them")

| Question | Taken | The other way |
| --- | --- | --- |
| Forge ABI 4, or 3 as the ADR says | 4. Main already loads ABI 3 plugins with the old port table | 3, if no plugin outside this repo was ever built |
| Read and write syntax | `target_(ctx)` and `range_.set(ctx, value)`, the plugin-author reviewer's pick | `*target`, which needs the port to hold the context. `get`/`set` both |
| `registry.add<T>` makes one `T` at load | Yes. A constructor with side effects keeps a manifest by hand, which the engine holds against the class at start | A static port list beside the class, written twice |
| Shared ports | A member class (`Pilot`) | A base class, whose ports would come first in the catalog |
| Checks | Functions over `Value` | Over `T`, once a check is no longer asked before a node exists |
| PR size | About 1400 changed lines, over the 1000 rule. Three reviews each added fixes that belong with the contract | Split the example and README into a second PR |

**Cost, measured** (`g++ -O2`, this machine, a loop of five million calls over a fake context)

| | ns |
| --- | --- |
| Read `In<double>` | 4 |
| Read `In<std::string>` | 6 |
| Read `In<Waypoint>` (a nested `Point` and a float) | 36 |
| Write `Out<Waypoint>` | 92 |
| Make a node with four ports | 584 |

A tick is 100 ms, so a struct read converts every tick and nothing is cached. A node builds its
port table when it is made, so starting a tree of 10000 nodes spends about 6 ms there.

**Not built yet**

| Missing | Until then |
| --- | --- |
| `InAll<T>` and a filter on a binding (ADR 0002) | Nothing: a port holds one value |
| A check written over `T` | `std::get<double>(value)` in the check |
| An output bound to a key of `optional<T>` | The types must match |
| A fallback tree with a node that cannot be made | The Core ends when the fallback is needed, as it does for a constructor that throws there. A start or an edit with such a node is refused and what flies goes on |
| A struct with an empty base class (`struct W : Tag { double r; };`) | Wrongly refused by the every-field check, which counts the base as a field. Give the struct no empty base |
| Which item of a list a refusal is about | It names the field that holds the list |
| Which field of a tree's literal does not fit (build order 3, with struct literals in a file) | `port 'band' takes a example.Band`, article and all. Only `from_value` names the field, which a test's fake context reaches and the engine, which coerces first, does not |
| A fake context for an author's test (issue #42) | A fake is keyed by a port's place and applies no default. In the tree, a test runs the node in the engine, as `plugins/example/tests` does. The copied example builds no test out of tree |
| A port's name held to any rule, a port declared outside the constructor | The first loads. The engine refuses the second at start |
| A struct port set in a mission file (build order 3) | `Within`'s `band` takes its default or a key. A test binds a `Record` literal |

## 2026-12-16 Values and types (ADR 0004, build order 1)

The blackboard held five types. It now holds one value form that carries any plugin's struct, and
the Core reads it with no plugin code. Ports and files still use the old spellings until build
order 2 and 3.

```cpp
struct Waypoint { Point at; double radius; };
POSEIDON_STRUCT(Waypoint, "nav.Waypoint", at, radius)   // the one line an author adds

Value value = Waypoint{{10, 0, 5}, 2};                  // in
auto waypoint = ctx.get<Waypoint>("target");            // out
```

```mermaid
flowchart LR
  plain["Plain C++<br/>struct, enum, vector, optional"] -->|"Convert&lt;T&gt;"| value["Value<br/>fields by name"]
  plain -->|"type_of&lt;T&gt;()"| type["Type<br/>kind, name, fields"]
  file["A file or a client<br/>any field order, ints for floats"] -->|"coerce(value, type)"| value
  type --> table["Registry::types()<br/>one description per name"]
```

**Decisions**

| Decision | Why | ADR 0004 said |
| --- | --- | --- |
| In memory a struct value is its fields by name, an enum value is its symbol | A value prints without its type, and a file's map reads into one before any type is known. This is not the wire form: see below | Self-describing |
| `Value` has ten shapes. `Type` says which a port takes. `coerce` is the only place the two meet | YAML, the wire and the blackboard already called `coerce` at every edge | One closed form |
| `Type` is a value compared field by field. The registry keeps one per name and refuses a second description at load | Two plugins that disagree on `nav.Point` are caught before either runs | Name plus a hash. The hash comes with the wire, build order 3 |
| A plain value converts to `Value` on its own, always by its description. Back is `from_value<T>` or `ctx.get<T>` | `{"target", Waypoint{...}}` in a test or a default reads as what it is. An int that does not fit throws, in and out | Forge converts at the port |
| The macro takes member names, and Forge binds each by name. A field left out, a stray comma or a field type Poseidon cannot carry stops the build with a sentence that says so | A list bound by position would swap two doubles in silence | One field list |
| `Type::Float` still works: a kind converts to its type | Ninety call sites did not change. Build order 2 replaces them | |
| A file still names only `bool`, `int`, `float`, `string` and `vec`, which is `list<float>`. Errors and the catalog say `list<float>` | The YAML format does not change here. Removing `vec` needs struct literals in a file, so it goes with build order 3 | `vec` goes |
| A struct or enum name is identifiers joined by dots, a field or symbol is an identifier | Names go into YAML and onto the wire next, where `list<nav.Point>` must not be a struct's name | `namespace.Name` |
| Forge ABI 3 now | A plugin built before this would be read wrongly | ABI 3 |

**Cost, measured** (release build, this machine)

| | ns |
| --- | --- |
| Read a float | under 1 |
| Read a `Waypoint` (four floats, nested) | 17 |
| Make a `Waypoint` value | 86 |
| The blackboard's check on writing it | 228 |

A tick is 100 ms, so no cache.

**Not built yet**

| Missing | Until then |
| --- | --- |
| `set`, `map`, `expected` | Designed in the ICD's "Values and types": a set is a sorted list, a map a sorted list of `[key, value]` pairs, an expected is `[ok, value or error]`. Built when first used, in the shapes `Value` has, each a kind added after `Enum` |
| The wire form of a value (build order 3) | The ICD's stands: no field names, an enum as its ordinal, a struct's values in declared order, so team topics stay small. The Core converts at the API with the type table. The ICD carries time and duration in ms and `Value` holds ns, so one of the two must change for a round trip |
| `nav.position` as a struct (ADR 0004 call 5) | Still `list<float>` in the platform profile. It changes with `vec`, in build order 3 |
| A struct field marked as the instance key (ADR 0002) | Team milestone. `Type` has no place for it, so adding it then changes `Type` and bumps the Forge ABI |
| A version in the type table | ADR 0004's table has one. Here a changed struct is a different type under the same name, refused at load |
| A struct that holds itself (a tree of tasks) | `type_of` throws, so the plugin is refused at load |
| An enum told apart from a string by the value alone | `"Run"` fits `nav.Gait`, and a `Gait` fits a string key. The type tells them apart |
| Structs, enums, `id`, `time`, `duration` in YAML and Triton (build order 3) | `to_yaml` refuses them, the catalog sends their kind unset. Nothing in the tree uses one yet |
| Why a value does not fit | "takes a nav.Waypoint", not which field |
| A field added without breaking saved missions | A changed struct is a different type |

## 2026-12-15 The platform file names the Io that runs

Sixth fix from the prototype review. The engine made every registered Io, and the simulator is
prebuilt into the image. So a mounted platform adapter that declares the profile's keys stopped
the Core with `world key 'nav.position' is declared twice`.

```yaml
# platform.yaml               # runs
sim: { current: [0, 0.5] }    # the simulator only
---
holoocean: {}                 # the adapter only, though the simulator is loaded too
---
core: { name: auv1 }          # every Io, as before
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| A file that names an Io runs only the Ios it names. A file that names none, or no file, runs them all | Naming an Io already meant "this is my platform". Every file and test written so far keeps its meaning | Not specified |
| The Core flies with a second registry: every node, the named Ios. Ten lines in `main.cpp` | The compiler and the engine number the keys from the same registry, so both must see the same Ios. Neither changed, and nor did Forge | Not specified |
| Each loaded Io the file leaves out is printed at start: `io holoocean is loaded but does not run` | Before, a second adapter stopped the Core. Now a mounted adapter the file forgot would fly the simulator in silence | Not specified |
| The catalog (`poseidon-core` with no arguments) still lists every loaded Io | It answers "what is installed" | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| A hint in the "declared twice" error | It names the key, not the two Ios or the fix |
| The chosen Ios in the API | `catalog/identity` does not say what runs |

## 2026-12-15 Restart: the Core knows a mission was interrupted

Fourth fix from the prototype review. A Core killed mid-mission came back idle, with nothing
remembered and nothing said.

```mermaid
flowchart LR
  fly["mission flies<br/>record: 0 route"] -->|"crash, kill,<br/>watchdog"| boot["Core starts,<br/>finds the record"]
  boot -->|"restart 1 to 3"| back["fault + fallback tree<br/>record: n route"]
  boot -->|"restart 4, or<br/>restart: idle"| idle["fault + idle<br/>no record"]
  back -->|"ends, or a stop"| none["no record"]
  back -->|"up for 100 ticks"| steady["record: 0 route"]
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| The record is one file, `interrupted` in the `state` folder: a count and the mission's name | The Core needs to know only that something flew, and what to call it | The interrupted mission is recorded on the volume |
| It is there while the mission or the fallback tree after it flies, and written before the tick is published | A mission a client saw running is on record. A crash in the fallback tree is an interruption too | Not specified |
| A start that finds it raises a fault, `a restart of the Core interrupted mission 'X': ...`, and prints it | A client sees the summary's fault count and, after the fallback policy, `failed, the fallback tree is flying`. The text goes out with the first tick, about a second before a client can connect again, so in practice it is in the Core's log only | Reported to clients, cause `restart` |
| `restart: fallback` (the default) flies the fallback tree, `restart: idle` waits | Architecture default: the fallback tree if one is configured, otherwise idle | The same |
| The fourth start in a row that finds the record stays idle. A Core up for 100 ticks starts the count again. The count is on file before the fallback tree's nodes are made, and the watchdog is armed before that too | R6: a tree that ends the Core every time must not fly forever | Count boots that did not reach N healthy ticks |
| SIGINT and SIGTERM remove the record | The Core was told to end and stops the mission itself. Nothing was interrupted | Not specified |
| Without `state` nothing is kept | The headless flight and the tests need no folder | Not specified |
| `deploy/` now has a fallback tree, a time limit of an hour and a `state` volume | The review found the shipped example had none of the three | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| `restart: resume`, the interrupted mission again from its root | It needs the mission as it was flown, live edits included, which nothing saves yet |
| The cause `restart` on mission events (number 5 is reserved in Triton) and the mission's ID in the summary | A wire change. The fault names the mission |
| Settings changed over the API that survive a restart (R12) | Settings come from the file only |
| A record that survives power loss mid-write | The file is renamed into place, not synced |
| The interrupted mission's name to a client | A wire change: the fault's text is gone before a client connects. It is in the Core's log |
| A bound on a fallback tree that ends the Core after its 100th tick | It flies again on every start. The container's `on-failure:5` is the bound |
| The record written off the tick thread (R16) | A small write on the tick thread when a mission starts or ends. The watchdog covers a disk that blocks |

**Pain point:** a mission started while the fallback tree flies after a restart inherits the count of restarts, and the start's reply goes out a moment before the record is written.

## 2026-12-15 Real time: a late tick is skipped, not caught up

Third fix from the prototype review. The served Core counted time in ticks and, after a stall,
ticked with no wait until it had caught up.

```mermaid
flowchart LR
  subgraph before["Before: catch up"]
    direction LR
    a1["tick 7<br/>runs 0.35 s"] --> a2["8, 9, 10<br/>at once"] --> a3["tick 11"]
  end
  subgraph after["Now: skip"]
    direction LR
    b1["tick 7<br/>runs 0.35 s"] --> b2["fault:<br/>3 skipped"] --> b3["tick 11<br/>on its period"]
  end
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| A tick that runs past its period skips the ticks it ran over | Catching up sends a burst of commands built from one stale reading, and a real input's samples age out during it | R17: unstated, skip or catch up |
| A served tick's time is the steady clock's at its start, not its number times 0.1 | An age, a Timeout and the mission's time limit count seconds whatever the ticks did | Monotonic, injected with the tick source |
| An overrun is a fault, `the tick overran its period: N skipped`, with the next tick's events | The operator sees a slow Core before the watchdog ends a hung one. It fails nothing | A warning fault |
| `engine.fault(what)` lets the caller of `tick` report it | The engine does not know the period. Its caller does | Not specified |
| The headless flight still counts ticks | It has no clock, which is what makes it repeatable | A manual tick source |
| A `tsan` preset and CI job, beside `asan` | `Engine::push` is the one place two threads meet, and now a test crosses it: an Io with its own thread | `tsan` from the night the tick thread exists |
| `tsan.supp` silences what Zenoh does inside `libzenohc.so` and the threads it leaves, with `called_from_lib` and `thread`, not `race` | Zenoh ships prebuilt, so the sanitizer sees half of its locking: 137 false races in 22 tests. `race:libzenohc.so` would also hide a race in Poseidon code that runs on a Zenoh thread, as a real Io's callback will | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Naming the node that was slow, per-node tick timing | The fault says only that the tick overran |
| A batch of samples latched as one (R10) | Each key is latched alone, so a position and a heading can be a push apart |
| A real input with a thread: HoloOcean | The test's `Beacon` |

**Found by the `tsan` job:** the flag that SIGTERM sets was a `volatile sig_atomic_t`, written by the handler on whichever thread took the signal and read by the tick thread. It is now a lock-free atomic.

**Pain point:** with `called_from_lib` alone, a callback closure made on one thread and called by Zenoh on another reports a false race in zenoh-cpp's `closures.hxx`. The Core has no such callback yet: its queries wait in a channel for the tick thread.

**Pain points**

- A Core that overruns every tick reports a fault every tick.
- After a suspension the simulator takes the whole gap as one step.

## 2026-12-15 Sanitizers in CI

Second fix from the prototype review. Every test now also runs under AddressSanitizer and
UndefinedBehaviorSanitizer, in a CI job of its own: `cmake --workflow --preset asan`.

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| One preset, `asan`, carries both sanitizers | They run together, and one more build is the cost of a CI job | An `asan` preset from the first commit |
| An undefined-behavior finding ends the process | By default it prints and carries on, and the test passes | Not specified |
| A finding aborts: the test preset sets `abort_on_error=1` for both sanitizers | A sanitizer exits 1 by default. CTest ignores the exit status of a test judged by what it printed, and a test of a refusal expects 1. A process that dies of a signal fails either way | Not specified |
| The whole suite runs, the two-process tests too | The Core that `api_tests` and `cli_tests` spawn is the instrumented one | Not specified |
| The toolchain image gains `libclang-rt-dev` and `llvm` | The sanitizer runtimes are only a recommendation of `clang`, which the image installs without. `llvm` brings the symbolizer, so a finding names a line | Not specified |
| A job of its own, beside lint and tests | It builds everything a second time. In line it would double the wait | Not specified |

**Pain points**

- The hung-flight tests expect the watchdog's SIGABRT, and a sanitizer finding in them now ends
  the same way. The report in the test's output tells them apart, the result does not.
- g++ carries its sanitizer runtimes and the image's clang did not, so a clean local run said
  nothing about CI.

**Not built yet**

| Missing | Until then |
| --- | --- |
| ThreadSanitizer | Nothing in the repo pushes telemetry from a second thread yet. It comes with the first test that does |
| Coverage, fuzz targets for the YAML reader and the API's decoder (R15) | The reader's limits have tests. The review's lifecycle fuzz was a scratch program |

## 2026-12-15 Watchdog: a hung tick ends the Core

First fix from the prototype review. One blocked plugin call used to leave a Core that looked
alive and answered nobody: `stop`, `state` and discovery all timed out, and SIGTERM was ignored.

```mermaid
flowchart LR
  tick["Tick thread"] -->|"beat, once a tick"| dog["Watchdog thread"]
  dog -->|"two looks, no beat"| abort["abort"]
  abort --> platform["Platform: command timeout"]
  abort --> restart["Container: restart, idle"]
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| A thread in `poseidon-core` aborts the process 1 to 1.5 times `watchdog_seconds` after the last tick. Default 2, a `core:` setting | The API runs on the tick thread, so a hung tick can answer nothing. Only another thread can act, and all it can safely do is end the process | R5: abort after a set number of missed periods |
| It looks twice, half the limit apart, and needs both looks to find no beat | A process that was suspended wakes with its watchdog thread first. One look would abort a healthy Core | Not specified |
| It guards the headless flight too | A hung flight in CI should fail in seconds, not at the job's timeout | Not specified |
| It is made before the engine and starts counting at the first tick | A slow start is not a hang. A node whose stop blocks while the Core shuts down is: SIGTERM then ended the loop and hung in the engine's teardown | Not specified |
| No off switch. The limit is from 0.5 to 3600 seconds | Under five tick periods a healthy Core is aborted. Under a debugger, set an hour | Not specified |
| `deploy/compose.yaml` restarts the Core on failure, five times at most | The abort is only useful if something follows it. Any failed exit restarts, a bad platform file included, so the tries are counted | The container's restart policy |

**Not built yet**

| Missing | Until then |
| --- | --- |
| What the restarted Core does: the interrupted-mission record and the restart policy | It comes back idle and remembers nothing. Commands decay to their failsafes |
| The Core's own limit on crash loops (R6) | Compose's five tries |
| Naming the node that hung | The abort message says only that the tick hung |
| A slow tick that is not hung: overrun warnings | Nothing between "on time" and "aborted" |

**Pain points**

- An abort skips every destructor, so a plugin's hardware is left as it was. That is the
  platform's command timeout to handle, and the simulator has none.
- CTest fails a test that dies of a signal whatever it printed, so the headless test runs under
  `sh` to read the exit status.

## 2026-12-15 Bad values are refused before they fly

A port can say what its value must be. The Core asks at two moments, with one function:

```mermaid
flowchart LR
  lit["literal<br/>speed: -3"] -->|"compile: file, start, live edit"| chk{"Port::check"}
  key["key's value<br/>speed: $nav.speed"] -->|"every read, at the tick"| chk
  chk -->|"literal fails"| ref["refused: node 3 (MoveToWaypoint):<br/>port 'speed' must be a number above zero.<br/>The running mission is untouched"]
  chk -->|"key's value fails"| flt["the node fails with a fault,<br/>before it builds a setpoint"]
  chk -->|"passes"| node["the node gets the value"]
```

Before this, `set demo 4 speed=-3` went live and failed the mission on the next tick.

| Port | Must be |
| --- | --- |
| MoveToWaypoint `target`, Drift and Loiter `center` | `[north, east, depth]`, real numbers, depth 0 or more |
| `radius`, `speed` of all three | A real number above zero |
| `position`, `heading` of all three | A point, a real number |
| PlatformReady `reserve` | 0 to 1 |
| Retry and Repeat `times`, Timeout `seconds` | 1 or more, zero or more |

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `Port::check` is a plain function, `string_view(const Value&)`: what the value must be, or nothing | A range, a list's shape and "depth is not negative" are all one line of C++. A function pointer compares, so `Port` keeps its `==` | Not specified |
| The compiler asks it of literals, the engine of a key's value at the read | The behaviors lost their own input checks: a node never sees a value its port refuses | Not specified |
| No stock checks in Forge. A plugin writes its own | Five small functions so far, and no two plugins share one yet | Not specified |
| A manifest whose default fails its own check is refused at load | The mistake is the plugin author's, and surfaces at startup | Not specified |
| Forge ABI 2 | `Port` grew a field | Bump on a breaking change |
| `expand` checks a `$key` against the interface port it is bound to | The error names the use (`node 4 (Leg)`), not a node inside the subtree | A type check at the interface |
| An inserted node that names a saved subtree is expanded on the way in, like the mission was at its first read | `tree/edit` and the engine did not change. The reply's `assigned` lists every node the subtree became | Subtree insert |
| The Core remembers its last 64 replies to `tree/edit` and `execution/start`, by client ID, request ID and key. The same request again gets the same reply | The CLI retries a lost reply under the same request ID, got `STALE_REVISION`, read again and applied the edit a second time | 256 replies for 10 minutes |

**Not built yet**

| Missing | Until then |
| --- | --- |
| An upper limit on speed: `speed=1e3` is accepted | A behavior does not know the vehicle. The simulator clamps to its `max_speed`. The limit belongs in the platform profile, on `autopilot.speed`, with the keep-in areas |
| The check in the catalog, for a client to show or apply before it sends | The port's description says it in words, and the refusal says it again |
| Inserting a subtree that has keys of its own | Refused by name. `engine.edit` takes no new keys |
| Replies that expire by age, and a cache that survives a restart | The oldest of 64 goes first. Revisions restart with the Core anyway |
| Checks across ports (Drift's return radius against its area) | None needed yet |

**Pain points**

- A refused subtree insert names nodes by their place in the inserted piece (`node 0 (LoiterFor)`),
  since they have no ID yet.
- A key's value is checked at every read, every tick. It is a function call per port.
- A fake `TickContext` in a plugin's unit test does not run checks. A test through the engine does.
- `sink`, the API test's mission that fails at once, used `reserve: 2`. That is now refused, so it
  uses 1.

## 2026-12-15 CLI: live edits and station handoff

The CLI now does all the API does. `demo/live.sh` is the "complete single agent" demo, in CI.

```mermaid
sequenceDiagram
  participant A as Station A
  participant C as Poseidon Core
  participant B as Station B
  A->>C: take, start demo
  A->>C: set demo 4 target=[30,20,5]
  C-->>A: revision 2, live
  B->>C: take
  A->>C: set demo 4 speed=1
  C-->>A: refused, permission denied
  A->>C: stop
  C-->>A: stopped
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| A station is a file with one UUID, written at the first run: `$POSEIDON_STATION`, else `~/.config/poseidon/station` | Control outlives a run. A second station on one machine is a second file | One client ID per installation |
| `Client` takes the ID. The CLI owns the file | The library still touches no disk | Not specified |
| An edit command reads the mission, then edits against that revision. Stale: it reads again, three times at most | Node IDs survive edits, so `remove demo 7` means the same node whoever edited in between | The client holds the revision it read |
| One command is one atomic edit: `set` with several ports, or one `insert`, or one `remove` | No edit script format to own | Batched ops |
| `insert` adds one node with its ports. A branch is built insert by insert | No tree syntax to own on a command line | A node with children |
| Values are written as `tree` prints them: `true`, `3`, `1.5`, `[60,40,5]`, `$key`, else a string | Copy from `tree`, paste into `set` | Not specified |
| In compose the station files live in a named volume, and `STATION=b` picks another | `run --rm` throws the container away | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Replacing a node in one edit (remove and insert together) | Two commands, two revisions |
| A way to write a string that reads as a number, a list or a key | `3` is sent as the integer 3 |
| Node type names in `watch` | Node IDs, which `tree` explains |
| A name for a station | Its UUID, which `take` prints |

**Pain points**

- A station file that cannot be written, or holds no ID, leaves the CLI with a new ID. It warns
  and goes on, because a stop must never wait on a file. A `take` can then hold control for one
  command.
- Two first runs at once write two IDs to one file. The later one wins.
- Station B's first `take` in the demo is also what creates B. `pass` needs B's ID first.

## 2026-12-15 The `poseidon` command-line client

`poseidon` lists, starts, stops and watches a served Core. `deploy/compose.yaml` now serves, and
`demo/live.sh` flies the demo from the CLI, in CI too.

```
poseidon [--core <name|id>]  cores | nodes | trees | start <tree> [--watch] | stop | state | watch
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `libs/triton_zenoh` is the client half only: discovery, the request header, timeouts, retries. The CLI and `api_tests` are both built on it | The test's client code moved, it was not copied. The server keeps its own key strings, because live edits are changing `api.cpp` tonight | One binding shared by server and clients |
| A command is a function and one row of `kCommands` in `main.cpp` | Adding an operation is two small additions. No parser library | CLI11, `poseidon mission start 3` |
| Every command first asks `poseidon/*/v1/catalog/identity`, then uses literal keys under the prefix of the Core it found | The only wildcard is on a read. `--core` is needed only when several Cores answer | Discovery, then the participant ID |
| Discovery returns at the first answer, and gives up after 5 s | A lone Core answers in a tick. Waiting 5 s on every command is not a tool anyone uses | Wait the whole Edit timeout |
| `start --watch` subscribes, then starts, and follows the events to the mission's end. Exit 0 only for a success | No event is missed, and a script can wait on a mission. `watch` alone never ends | Not specified |
| A new client ID with every run | Nothing reads it yet but the `MissionChanged` of a command | One per installation |

**Not built yet**

| Missing | Until then |
| --- | --- |
| The server's reply cache | A start retried after a lost reply prints "is already running" |
| The link multiplier, the Bulk timeout class | 2 s for commands, 5 s for lists, doubled on each of three retries |

**Pain points**

- A query to a Core that has not declared its keys yet returns at once with nothing, so the retry
  rule alone does not wait for a starting Core. Discovery polls instead.
- The summary can arrive before the events it sums up: they are two publishers with two
  priorities. `start --watch` prints events only.

## 2026-12-15 Station handoff: who holds control

One client at a time holds control of a Core. While it does, no other client starts or edits.
Every client stops, always.

```mermaid
sequenceDiagram
  participant A as Station A
  participant C as Poseidon Core
  participant B as Station B
  A->>C: authority/control, holder A
  A->>C: execution/start
  B->>C: tree/edit
  C-->>B: PERMISSION_DENIED
  B->>C: authority/control, holder B
  C-->>B: OK, holder B
  C->>A: status/events: ControlChanged, holder B
  A->>C: execution/start
  C-->>A: PERMISSION_DENIED
  A->>C: execution/stop
  C-->>A: OK, APPLIED
```

The two-process test flies exactly this, then B passes control back and A gives it up.

| Request `holder` | From | Result |
| --- | --- | --- |
| The sender's own ID | Anyone | The sender holds control, whoever held it |
| Another client's ID, or empty | The holder | That client holds control, or nobody does |
| Another client's ID, or empty | Anyone else | `PERMISSION_DENIED` |

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| One operation, `authority/control`, with one field: who should hold control. Take, pass and give up are the same request | One handler and one event cover all three | Not specified beyond "another asks, the holder can relinquish" |
| A station is a client ID. Nothing is signed | The header's principal range stays reserved. Control here stops accidents between honest stations, not an attacker, who can claim any ID | Signed principals, checked offline against a trust root |
| Anyone can take control at any time | A holder that is out of reach must not strand the vehicle. This is the "open" adoption policy, without the check that the holder is really gone | Open, succession or rank override, chosen in the authority configuration |
| Nobody holds control after boot, and then every client commands | The CLI makes a new client ID per run, so it could not hold control from one command to the next. One station needs no ceremony | Not specified |
| `execution/stop` is never refused. It needs no header: an empty payload stops | Devon: there is always a way to stop the robot | Act permission for every command |
| `serve` answers stops first, then control, then the rest | A command that applies holds the requests behind it for a tick. With edits ahead of it, a stop waited a tick per edit: 4 s behind 40 of them | Not specified |
| The check is one line in the request pipeline, on the operations marked `guarded`: `tree/edit` and `execution/start` | An operation added later is guarded by a flag, not by remembering to check | A fixed pipeline with an authority stage |
| A change of control is a `ControlChanged` event, and `execution/state` names the holder. The summary does not | The summary goes out every second on the weakest link, and a client ID is 16 bytes | An authority summary in the beacon |
| `tree/edit` must name the revision it was made against, `base_revision`. Any other gets `STALE_REVISION` with the latest revision, and changes nothing | Two clients cannot overwrite each other, and an insert sent twice is applied once. One check does both jobs | Same, plus a reply cache |
| `base_revision` is a field of `EditTreeRequest`, not of the header | Only one request uses it | In `RequestHeader`, "set on `EditTree` only" |
| No reply cache | With the revision check every operation is safe to send twice: start, stop and control are idempotent. The cost: a client whose reply was lost gets `STALE_REVISION` for an edit that worked, and finds it in `tree/get` | 256 replies for 10 minutes, by client and request ID |

**Not built yet**

| Missing | Until then |
| --- | --- |
| `poseidon` commands to take and pass control, and a client ID the CLI keeps between runs | Only the API has it. Needs the CLI (PR 14) on main |
| Asking the holder for control, and the holder saying yes or no | Take it |
| Permission levels (observe, propose, act), proposals, delegation | A client holds control or does not |
| Control that survives a Core restart | Nobody holds it after boot |
| Revisions that survive a Core restart | They start at 1 again, so a client holds a revision together with `boot`, and reads the mission again when `boot` changes |
| A stop from a payload that is no message at all | An error reply. Send nothing, or a `StopMissionRequest` |
| A stop that only the holder can undo | After anyone's stop, the holder starts again |
| Keep-in areas and constraints under authority | Not started |

**Pain points**

- A stop from a station without control is the right default, but it is also the easiest way for two stations to fight: A stops, B starts, A stops. The events name who did it, nothing prevents it.
- "Taken at any time" means control is a courtesy until identities are signed. Worth a conversation before a second real station exists.

## 2026-12-15 Live mission editing

A client reads a mission with `tree/get`, changes it with `tree/edit`, and if the mission is
running the vehicle flies the change from the next tick. Three ops, each a few bytes:

```mermaid
flowchart LR
  a["Sequence 1<br/>leg 2 ▶ · leg 3"] -->|"set 3 target [14,0,0]"| b["Sequence 1<br/>leg 2 ▶ · leg 3′"]
  b -->|"insert under 1, last: leg"| c["Sequence 1<br/>leg 2 ▶ · leg 3′ · leg 4"]
  c -->|"remove 3"| d["Sequence 1<br/>leg 2 ▶ · leg 4"]
```

Leg 2 is running the whole time and is never stopped. The two-process test does the first arrow.

```mermaid
sequenceDiagram
  participant CL as Client process
  participant A as Api, between ticks
  participant E as Engine
  CL->>A: tree/edit, library ID, ops
  A->>A: ops on a copy of the draft, new IDs, compile
  A->>E: engine.edit(tree), if this mission is running
  A-->>CL: OK, revision, assigned IDs, live
  E->>A: next tick: IDLE of what the edit stopped, Edited, then statuses as usual
  A->>CL: status/events: MissionChanged RUNNING, cause EDITED
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| Three ops: `set` a port, `insert` a node with all below it, `remove` a node with all below it. A request is a list of them, applied all or none | Replace is remove plus insert in one request. A parameter change is one `set` | Six ops: add, remove, move, update, bind, declare |
| The compiler is the only validator. Ops run on a copy, and only a result that compiles is kept | No second rule book. A request that goes through a state that does not compile is fine if it ends in one that does | Edit freely, compile on request |
| The Api keeps a draft per mission, made at its first get, edit or start: subtrees expanded, every node numbered. One `tree/edit` serves a mission that is running and one that is not | A live edit is an edit that happens to find its mission running. A start flies the draft | A tree store, with create and delete |
| A node ID lives in the draft (`NodeDef::id`), counts up from 1 and is never reused. An inserted node gets the next one | IDs hold across edits and across starts, until the Core restarts. The first numbering is depth first, so nothing on the wire moved | Same, and written back to YAML |
| `engine.edit(tree)` keeps a node, object and status, when its ID, type and resolved ports are unchanged, and its children are unchanged up to the last one it ever ticked. A node made new at an old ID still counts as ticked | A composite counts its place in children it has ticked. Behind those, a child can come or go without the composite knowing | Kept if ID, type, bindings and chain of parents are unchanged. Composites track position by child ID |
| Every other node is new. If it was running, it and all below it are stopped with `StopReason::Edited`, by the engine's own `halt` | One stop path. The parent of a stopped child ticks it again as a fresh node | Same, plus "restart from the root when unsure" |
| The engine reports an `Edited` event after the stops. Events before it use the old tree's indexes, after it the new tree's | The same rule `Started` already follows. The Api swaps its index-to-ID table on it | Not specified |
| On the wire a live edit is `MissionChanged` RUNNING with cause `EDITED`, the new revision and the client. It voids nothing | A watcher knows to call `tree/get`. Kept IDs still mean what they meant | Not specified |
| A live edit holds the requests behind it for one tick, like a start or a stop | One edit per `Edited` event, so the table swap cannot pair with the wrong one | Not specified |
| An edit has at most 256 ops, and an insert that takes the draft past `kMaxNodes` or `kMaxDepth` is refused on the spot | Every op walks the draft on the tick thread. A 1.7 MB request once crashed the Core | Not specified |
| The compiler refuses an ID used twice and a tree over `kMaxNodes` or `kMaxDepth`, and names a node by its ID when it has one | Edits reach it without passing the YAML reader's limits | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Declaring a key, and inserting a saved subtree, in an edit | `engine.edit` refuses a tree with other keys. An insert uses node types only |
| Move, and wrapping a node in a decorator | Remove and insert, which makes the moved node new |
| Replacing the root | `INVALID_ARGUMENT` |
| Saving a draft to the library, and editing a subtree's definition | Drafts and revisions are gone when the Core restarts |
| A Parallel that keeps running when a ticked child is removed | The Parallel is new and starts its children again |
| "An edit can ask for a restart from the root" | Stop and start |

**Pain points**

- A node whose port changes is new even if it is not running, so its last `SUCCESS` is replaced by
  `IDLE`. A watcher sees a finished leg go blank when its target is edited.
- A `set` on a finished earlier child answers `live`, yet changes nothing this run: the Sequence
  is past it. A `set` on the running child restarts that child only. The design resets the
  Sequence for any edit at or before the running child.
- Changing a decorator's setting, say a Timeout's seconds, stops the behavior under it. The
  behavior starts again on the next tick, with the new timer.
- `engine.edit` builds a fresh object for every node and then moves the kept ones over them.
- The rule "unchanged up to the last child ever ticked" trusts every composite to count only
  the children it has ticked. A plugin composite that precomputes over all its children breaks it.
- A child ticked in an earlier run of a repeated subtree still counts as ticked, so the rule is
  stricter than it needs to be inside a Repeat.

## 2026-12-15 The API server: start, stop and watch over Zenoh

Second part of the Zenoh API. `poseidon-core <platform.yaml>` now stays up and serves the Triton
messages, and a second process starts a mission, watches it and stops it. This is the live
operator stop.

```mermaid
sequenceDiagram
  participant CL as Client process
  participant A as Api, on the tick thread
  participant E as Engine
  CL->>A: execution/start, library ID 5
  Note over A: waits in a queue until the next tick
  A->>E: serve: compile, engine.start
  A-->>CL: OK, APPLIED
  E->>A: tick, then its events
  A->>CL: status/events: MissionChanged RUNNING, then the new tree's node statuses
  A->>CL: status/summary, at once and then every second
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| The Api has no thread. Each operation is a Zenoh queryable with a 16-deep queue, and `api.serve(engine)` empties them before each tick | No mutex, no command queue of ours, and a handler may call the engine directly. A reply waits at most one tick, 0.1 s | An API server thread, and a queue to the tick thread |
| After a start or a stop is applied, the requests behind it wait for the next tick | The engine's events for one tick then belong to one command, so `MissionChanged` can be put in the right place among them | Not specified |
| `MissionChanged` is written where the engine's `Started` event sits | The old tree's last statuses come before it and the new tree's first come after it, in the same batch | Mission change, then statuses |
| Wire node ID = engine index + 1. `active_node` goes back to 0 when that node stops running | 0 is "no node", as the messages now say | Same |
| The Api's own record of the mission is the `Summary` message it publishes | One struct is the state, the reply to `execution/state` and the publication | Not specified |
| A library ID is the tree's place in name order, counted from 1 when the Core starts | The library is a folder read at startup. Nothing is saved while it runs, so nothing can shift | Assigned on first save, stable for the life of the library |
| Start policy: refuse while busy. The same mission again is `NO_EFFECT`. The fallback tree does not block a start, and a stop ends it | The engine can replace, but nothing asks for it yet | A setting chooses reject or replace |
| No reply cache | Start and stop are safe to repeat: the retry of an applied start is `NO_EFFECT`, of a stop too | 256 replies for 10 minutes |
| `boot` is the Unix time the Core started | It differs after a restart without a file to keep. It goes backwards if the clock does | A counter on the volume |
| Identity is `core: { id, name }` in the platform file, and the Core will not serve without it | The document's override. The platform profile has no identity keys yet | From the platform, else the override, else wait |
| Zenoh is configured by the file `$ZENOH_CONFIG` names, else Zenoh's defaults | Zenoh's own mechanism. Endpoints, mode and scouting are a deployment's business | Not specified |
| Serving ticks on the wall clock, ten a second, until SIGINT or SIGTERM | A client lives in real time. The headless flight still runs as fast as it can | A tick source |
| The test is two processes: `api_tests` spawns the Core and is its client, on `tcp/127.0.0.1:17447` with scouting off | The real binary, the real transport, no container needed, and it runs in the image build too | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| The snapshot | A reader that joins late, or sees a gap, knows the mission from the next summary and node statuses from the next change |
| An event when the fallback tree ends | `fallback_active` in the summary, published at once |
| The other 16 operations, `catalog/keys` and `catalog/types` among them | A query for one times out. The Core cannot say `UNSUPPORTED` for a key it does not declare |
| Port defaults and world keys in the catalog | No message carries a `Value` yet |
| Identity from the platform, and waiting for it | The Core stops with an error if `id` or `name` is missing |
| `deploy/compose.yaml` serving | It still prints the catalog. The CLI feature needs it to serve, with a platform file and a port |
| The track while serving | Only the headless flight records one |

**Pain points**

- A mission is compiled on the tick thread, so a big one delays a tick.
- Requests are answered per operation, not in the order they arrived. A stop and a start sent by
  two clients in the same tenth of a second can be answered start first.
- The client half of the binding (timeouts, retries, request IDs) lives in the test. The CLI
  needs it as a library.
- Zenoh's default configuration listens on IPv6. In a container without it the session fails to
  open, and the fix is a config file.
- One port for the test, so the five API tests cannot run in parallel (`RESOURCE_LOCK`).

## 2026-12-15 Triton messages and Zenoh in the toolchain

First of two parts of the Zenoh API. This one is the contract and the tools: `triton.proto`, and
an image that can build against Zenoh. The server in the Core and its two-process test follow.

```
poseidon/<participant_id>/v1/
├── catalog/    identity  nodes        query
├── library/    list                   query
├── execution/  start  stop  state     query
└── status/     summary  events        published
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| Triton is one file, `libs/triton/proto/poseidon/triton/v1/triton.proto`, with the six operations and two publications above | The smallest set a second process needs to start a mission and watch it. The package name is what the wire sees, so splitting the file later breaks nobody | Twelve files, 22 operations |
| A field of the interface document that is not served yet is a `reserved` number | Adding it later is an addition, never a renumbering | Not specified |
| Field numbers follow the order of the document's class diagrams | It fixes only `header = 1` and the summary's 1 to 8 | Same |
| `library/list` is in the first set | A start names a library ID, and a client has to learn it somewhere | In scope of the Library group |
| Every enum value starts with its enum's name: `NODE_KIND_SUBTREE`, `MISSION_CAUSE_FAILED`, `RESULT_CODE_OK` | Protobuf enum values share the package's scope, so a bare `SUBTREE`, `FAILED` or `COMMAND` can be used once, and the next enum to want it could not have it | Bare names: `SUBTREE`, `OK` |
| A node ID on the wire is never 0, and 0 means "no node". This Core sends the engine's index plus one | `active_node` must tell "nothing runs" from "the root runs", a fault must be able to name no node, and the document's `KeyRef` already keeps 0 for the world scope | Node 0 is not ruled out |
| A node ID is the Core's to give. It holds until the next mission change that voids statuses. Depth-first numbering is what this Core does, not the contract | Live edits add and remove nodes of a running tree, and a place in depth-first order would shift under them | Assigned by the Core, written `n12` in YAML |
| `StartMissionRequest` keeps field 3 for the mission's typed arguments | ADR 0002 item 3: a declared command is a mission with a typed signature | Not in the document |
| `vec` is a `LIST` whose element is `FLOAT` | The Core's five types fit the document's `TypeRef` as it is | Same |
| A mission change to `RUNNING`, or with cause `FALLBACK`, voids every node status and ID a reader holds, and comes before the new tree's first status. So does a gap in the sequence numbers | Node IDs restart with every tree. This closes "old statuses are not reset" | A gap is recovered from the snapshot |
| The tests read the file's own descriptors: header first, a reply for every request, enum values prefixed, 0 unspecified, summary tags of one byte, a stop of 38 bytes | They hold for a later addition without being edited | `buf lint` or a unit test |
| Protobuf 3.21 from Ubuntu, the full runtime | `find_package` finds it, and the tests need descriptors | Protobuf |
| Zenoh 1.10.2: the released `zenoh-c` archive unpacked into `/usr/local`, and `zenoh-cpp`'s headers installed from its tag. `ARG ZENOH` pins both | Ubuntu has no package. Building `zenoh-c` from source needs a Rust toolchain in the image | Zenoh 1.10.x, stable API |
| The generated code is compiled without warnings or clang-tidy | It is protoc's, not ours | Not specified |
| CI builds the demo image with the other images | The demo step's five minutes now cover only the flight | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| The server | Next: `libs/core_api`, and `poseidon-core <platform.yaml>` serving it |
| The other 16 operations, values on the wire, the snapshot | Reserved numbers. No message carries a `Value` yet |
| `buf breaking` | Review, and the reserved numbers |
| The boot counter kept on the volume | `boot` only promises to differ after a restart. The server will send its start time in Unix seconds, which needs no file but goes backwards if the clock does |

**Pain points**

- `libs/triton` has no `include/` or `src/`: its header is generated, so it breaks the package
  shape.
- The Zenoh archive is named by Rust target, so the Dockerfile builds its URL from `uname -m`.
- Ubuntu's Protobuf is 3.21, three years old.

## 2026-12-15 Subtrees and the tree library

```yaml
# demo/trees/loiter_for.yaml, in the library      # demo/mission.yaml
tree: LoiterFor                                   - type: LoiterFor
kind: subtree                                       ports: { center: [15, 85, 0], seconds: 420 }
interface:
  inputs: { center: vec, radius: { type: float, default: 10 }, seconds: float }
root: ...  # ForceSuccess, Timeout, Loiter, bound to $center, $radius, $seconds
```

```mermaid
flowchart LR
  files["Library: .yaml files"] -->|"from_yaml"| lib["Library: TreeDef by name"]
  mission["Mission text"] -->|"from_yaml"| def["TreeDef"]
  def --> expand
  lib --> expand
  expand -->|"one plain TreeDef"| compile --> engine["Engine"]
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `expand(mission, library, registry)` inlines every subtree before `compile`. The result is an ordinary mission | The compiler, the engine and node ids did not change, and every binding is checked again against the real nodes | Subtree expansion inside the compiler |
| A subtree's interface is a list of Forge `Port`s on `TreeDef` | The same struct a node's manifest has, so a subtree binds and lists like a node | Same idea |
| Each use gets its own copy of the subtree's keys, named `LoiterFor#2.leg` in the mission's scope. A mission cannot declare or name a key with a `#` | One private scope in the blackboard, as before. Two uses cannot see each other, and the mission cannot see either | A scope per subtree instance |
| Inside a subtree a `$name` is a port, one of its keys or a world key. Anything else is an error | A subtree must not reach the keys of the mission that uses it | Same |
| An interface default is a literal, inputs only | A world key is reached by leaving the inner node's port unbound | `default` on inputs |
| No `requires` list | The compiler already rejects a tree whose nodes need a key nothing provides | `requires: [mobility]` |
| `Library` is a map of name to `TreeDef`. Reading a directory is 20 lines in `main.cpp` | Format (`from_yaml`), storage and expansion do not know each other. A database replaces those 20 lines | A tree store in `core_model` |
| The library is `$POSEIDON_TREES`, else `/var/lib/poseidon/trees`. The compose files bind-mount a folder there | Same pattern as the plugin mount, and a folder is easier to fill than a named volume | A named volume |
| A library entry that cannot be read, is not a tree or has a node type's name is reported and left out. The mission that needs it then fails to compile. A `$POSEIDON_TREES` that is no directory stops the Core | R16: one bad file must not stop boot. A wrong path is a mistake to fix on the bench | Same |
| The Core writes the mission as flown beside the track (`track.csv.yaml`), and the plot and `demo_tests` read that. A flight that would write over a file it reads is refused | Track ids count nodes after expansion. It is also R7's "expanded closure" | Not specified |
| A file is one document, at most 1 MiB, 10 000 nodes, 100 levels and a million values, counted through aliases. Expansion has the same node and depth caps | A 600 byte file of nested aliases is refused in milliseconds. An alias can name its own parent, which crashed the reader | R15 |
| A repeated field is an error | yaml-cpp kept the first or the last, depending on the call | Not specified |
| `Ref`, `Unbound`, `Port`, `NodeDef` and `TreeDef` have `==`, and the round-trip tests compare definitions | The saved text could agree with itself and still lose something | Round-trips |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Stable node ids in the file (`id: n1`), and an address for a node inside a subtree (R8) | The depth-first index of the expanded mission. Left for live edits, their first user, to choose the shape |
| The subtree as a node of its own in events ("LoiterFor is running") | Its root node stands for it |
| A type check where a `$key` is bound to an interface port | The compiler finds the mismatch at the inner node, and names that node |
| Checking a subtree by itself when it is saved (R7) | It is checked in every mission that uses it |
| Saving to the library, revisions, pinned subtree versions (R7, R14) | Files put there by hand, read at startup |
| Starting a saved mission by name | A path on the command line |
| The fallback tree as flown | The plot and `demo_tests` read `fallback.yaml` itself, so a fallback that uses a subtree flies right and is drawn wrong |

**Pain points**

- An error inside a subtree names the expanded node (`node 7 (Timeout)`), not the file or the use
  it came from.
- `DriftFor` and `LoiterFor` differ by one node type. A subtree cannot take a node as an input.
- The subtree tests live in `core_yaml`'s tests although `expand` is in `core_engine`: writing
  trees as YAML is a tenth of the lines.

## 2026-12-15 Failure handling and the operator's stop

`PLATFORM=fault.yaml docker compose -f demo/compose.yaml up --build` flies the demo mission on a
battery too small for it. The guard fails the mission at its reserve, 182 s in, and the fallback
tree brings the vehicle home.

![The fallback flight: the mission is cut short in the drift area and the vehicle comes home](demo-fallback.png)

```mermaid
flowchart LR
  mission["Mission"] -->|"root fails, or the time limit passes"| fallback["Fallback tree"]
  mission -->|"succeeds, or stop()"| idle["Idle: failsafes"]
  fallback -->|"ends either way, or stop()"| idle
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `engine.set_fallback(tree)` keeps a compiled tree. A failed mission hands over to it on the next tick | No disk and no compile at the moment it is needed. The grace period covers the one tick | Same |
| Nothing follows the fallback tree, a success or `engine.stop()` | The ladder's third rung is idle and the failsafes | Same |
| `engine.start(tree, replace)` returns false while a mission runs, unless `replace` | The start policy is one argument. Whoever holds the setting (the API) passes it | A configuration component |
| The fallback tree never blocks a start | An operator's new mission is the way out of it | Not specified |
| `engine.set_time_limit(seconds)` stops a mission that overstays, and it has failed | A mission with no Timeout must still end. The fallback tree has no limit: "hold here until told" is a fair one | Not in the docs |
| A `Started` event marks each handover | Node ids restart with every tree, so the recorder must know whose they are | Mission events that name the tree |
| The guard is a Condition, `PlatformReady`, first in a Sequence without memory | It reads `autopilot.engaged` and the battery against a `reserve`, so one node covers takeover and low battery. No engine rule to learn | Not in the docs |
| Behaviors still do not fail by themselves when the platform disengages | A tree without the guard keeps its old meaning. The guard is one line of YAML | Not specified |
| The operator's stop is the simulator setting `stop_at`: from that second the platform halts, surfaces and disengages, for good | The same override path as the flat battery. A headless run faster than real time has no operator to press anything | Not in the docs |
| Fault injection is the platform file, not a new part: a small `battery`, or `stop_at` | The profile has no command acknowledgement, so "a command fails" can only show as telemetry the tree reads | A simulator setting that makes a command fail |
| The platform file's `core:` map holds the Core's settings: `fallback` (a mission file beside it) and `max_seconds` | It is already the one configuration file. The reader needed no change | A configuration file, shape open |
| Exit status 0 only if the mission itself succeeded. The fallback's result is printed | A script must be able to tell "flew the plan" from "came home" | Not specified |
| In the track, the fallback tree's node ids go on from the mission's | One id column still names one node, and the plot reads both files | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| A stop the operator triggers while the Core runs (the API's StopMission, a signal) | `engine.stop()` is the call. Nothing outside the process reaches it yet |
| A takeover that ends: the platform hands control back | `stop_at` is for good. The fallback tree's guard fails and the Core goes idle |
| Restart policy and the interrupted-mission record | Nothing survives a restart yet |
| "Start on the mission already running succeeds without effect" | A tree has no identity to compare. The second start is refused like any other |
| Fault severity, and a mission-ended event with its cause | A fault string and the tick's return value |
| A limit on the fallback tree, crash-loop counting (R6) | A fallback tree that never ends flies until stopped |


**Pain points**

- The guard costs every mission a wrapping Sequence and two indents. A root-level `guard:` in the
  mission file, or the engine reading `autopilot.engaged` itself, would be less to write.
- After the operator's stop the mission fails and the fallback tree is started, only to fail on its
  own guard one tick later. The engine cannot tell "failed" from "taken from us".
- The fallback tree is ticked from a cold start: OneShot, Timeout and private keys start afresh,
  and it cannot ask why the mission failed.
- The reserve is a fraction of charge. Whether it is enough to get home depends on the distance,
  which the guard does not know.
- The plot draws the handover as one more colour change. It does not say where the mission failed.
- `max_seconds` is the Core's, so every mission flown on that file shares it. A mission cannot ask
  for more.

## 2026-12-15 Headless demo and track plot

`docker compose -f demo/compose.yaml up --build` flies `demo/mission.yaml` and draws the track.

![The demo track](demo-track.png)

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `poseidon-core <mission> <track.csv> [<platform>]` flies one mission and exits with its result | The smallest Core that runs a saved mission. The CLI feature replaces the arguments | A long-running Core driven over the API |
| Time is the tick count, 10 Hz, with no wait | The simulator has no clock, so 12 minutes fly in a tenth of a second | A tick source behind an interface |
| The platform file is a map of Io name to settings, read by `io_settings_from_yaml` | A mission must not name its platform, and the engine already takes this map | "Configuration file", shape open |
| The track is CSV written by the event sink: time, position, and the id and type of the running leaf node | The sink already sees all three. No recorder part yet | A recorder |
| A test holds the recorded track against the mission file: waypoints reached, Drift carried out and driven back, Loiter near its circle | "Mission succeeded" is also what a Timeout over a broken behavior prints | Not specified |
| The plot is a Python script in a `demo` image stage, not in the Core | matplotlib adds 490 MB the runtime image should not carry | Not specified |
| The plot reads the mission too: every `target` and `center` on the chart, and a panel of distance from the running behavior's point | The picture shows what was asked beside what was flown. Drift retraces one line on the chart, and is a sawtooth in the panel | Not specified |
| The demo folder is mounted, not copied into the image | Edit the mission, run again, no rebuild | Not specified |
| The picture is committed as `docs/demo-track.png` | The README shows it. The simulator is deterministic, so CI's artifact is the same picture | Not specified |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Real-time ticking | Needed for HoloOcean and hardware. The loop in `main.cpp` has no wait |
| An end for a mission that never ends | The Core flies it forever and the track grows. CI gives the demo 5 minutes |
| An operator stop | Ctrl-C. The platform's flat battery is still the only override |
| A check that the committed picture is the current one | Rerun the demo and copy `demo/out/track.png` after changing a behavior or the simulator |

**Pain points**

- Loiter flies a clean circle, but 3 m down-current of the one asked for, so its distance from
  the center swings between 8 and 16 m. Its steering has no term for the current.
- "Loiter for seven minutes" is three nodes and seven lines of YAML: ForceSuccess, Timeout, Loiter.
- The plot guesses the plan from port names (`target`, `center`, `radius`). A behavior that names
  its area differently is not drawn.
- The container writes into a mounted folder, so its user must match the host's: `DEMO_UID`.
- A track row belongs to the node that was running at the end of its tick, so a waypoint's last
  row is the tick before it arrived.

## 2026-12-15 Behaviors: MoveToWaypoint, Drift, Loiter

`plugins/behaviors`, prebuilt into the image. Each takes `position` from `nav.position` and
`heading` from `nav.heading`, and writes the three autopilot setpoints every tick.

| Node | Ports (default) | Does | Ends |
| --- | --- | --- | --- |
| `MoveToWaypoint` | `target`, `radius` (2), `speed` (1) | Drives straight at the target | Success within `radius`, over the ground and in depth |
| `Drift` | `center`, `radius`, `speed` (1) | Speed 0 inside the area. Carried out, drives back to half the radius | Never |
| `Loiter` | `center`, `radius` (10), `speed` (0.5) | Circles the center clockwise | Never |

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| A point is one vec, `[north, east, depth]`, and its depth is the depth setpoint | The profile's own shape for a position | Not specified |
| An area is a center and a radius | Enough for Drift. A polygon waits for standardized keep-in areas | Not specified |
| A bad input (not three real numbers, a radius or speed of zero or less) fails the node before it writes anything | No setpoint is ever built from a NaN, and the failsafes take over | Not specified |
| No behavior writes on stop or on success | The last setpoints hold for 1 s, then the failsafes. The next node writes within that second | Same |
| Over the target but not at its depth, MoveToWaypoint commands speed 0 and waits | Diving is slower than driving, and circling a point needs a turn radius | Not specified |
| Drift comes back to half the radius, not the center | The time spent driving is current over speed wherever it turns round, so the shorter trip only means shorter cycles. No extra port | Not specified |
| Speed is full only dead ahead and tapers to zero at 45 degrees off the bearing | At full speed a slow-turning vehicle circles a nearby point forever. A taper on `cos` still spiralled in at a crawl | Not specified |
| A target or center above the surface is a bad input | A typo in a sign should not read as "surface" | Not specified |
| Loiter steers by range alone: tangent on the circle, leaning in or out in proportion off it | One line, no state, and it also brings the vehicle to the circle | Not specified |
| The setpoint outputs are ports (`heading_setpoint`, ...) defaulting to the profile keys | An input and an output cannot share the name `speed` | Not specified |
| The tests load the built `sim` and `behaviors` plugins into the real engine | The plugin is tested as the Core runs it | A harness over a fake context |

**Not built yet**

| Missing | Until then |
| --- | --- |
| A reaction to `autopilot.engaged = false` | The behavior keeps writing setpoints the platform ignores |
| Crab angle into a current | A curved track. A current faster than `speed` is never beaten |
| Speed chosen to arrive at a time, or for least energy | The `speed` port |
| A depth tolerance of its own for MoveToWaypoint | `radius` is both: with the default 2 m, a 1.5 m deep waypoint succeeds from the surface |
| Loiter direction, and a check that the circle is flyable | Clockwise. A radius under the turn radius (speed over turn rate) gives a wider circle |
| Drift that drives up-current of the center | Cycles of about `radius / 2 / current` seconds each way |

**Pain points**

- Three nodes repeat the same four platform ports. A helper appends them, but a tree author still
  sees seven ports on a node that needs three.
- A manifest helper templated on the node class trips `performance-unnecessary-value-param`, so
  the three manifests are written out.
- Never-ending behaviors need a Timeout above them, and Timeout fails. "Loiter for five minutes,
  then go on" takes `ForceSuccess(Timeout(Loiter))`.
- Every behavior turns on the spot when its point is more than 45 degrees off, and Drift holds
  heading at speed 0. The simulator can. A vehicle that needs way on to steer cannot, and would
  need a minimum speed from the platform.
- The 45 degree taper is a constant. The right angle depends on the platform's turn rate, which
  the profile does not publish.

## 2026-12-15 Platform profile and simulated vehicle

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| The profile is two functions in a Forge header, `platform_telemetry()` and `platform_commands()` | Every platform Io and every behavior needs the same list, and a plugin links only Forge | Example keys in the architecture doc |
| Eleven keys. Engineering is the battery. Payloads and comms are one bool each | Enough for the three demo behaviors. RPM, fuel and link capacity wait for a behavior that reads them | Not specified |
| The frontseat's last word is one telemetry bool, `autopilot.engaged` | The tree can react to an override. Nothing lets it refuse one | Not in the docs yet |
| The simulator steps inside `send`, to the tick's time. No thread, no clock | Deterministic at any speed, and the engine needed no change | An input thread and an output |
| The simulator's override is a flat battery: stop, surface, disengage | A real reason for the platform to take over, with no test-only side channel | Not specified |
| `Engine` takes settings per Io name | The sim needs its current, and two Ios must not read each other's settings | Configuration file |
| A second vehicle is a second Core. Key names carry no vehicle id | ADR 0002: peers arrive as replicas through ports | Same |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Keep-in areas and constraints standardized beside authority | A behavior's own ports |
| The platform's command timeout when the Core dies | The sim only runs when the Core ticks it |
| An operator-triggered override in the simulator | The flat battery |
| Sensor noise | It would need a seed setting to stay deterministic |

**Pain points**

- `nav.speed` is over ground and `autopilot.speed` is through the water. In a current they
  differ, and nothing in a float says which is which.
- The simulator's first `send` only sets its clock, so the vehicle starts moving on the second
  tick.
- A plugin test cannot link the plugin, so `sim_tests` compiles `sim.cpp` in and calls
  `poseidon_register` directly.

## 2026-12-15 Mission files (YAML)

```yaml
poseidon: 1                # file format version
tree: survey
blackboard: { leg: int }   # private keys
root:
  type: Sequence
  ports: { memory: false }
  children:
    - type: GoTo
      ports: { target: [10, 0, 5], speed: $cruise, note: "$$5 a leg", done: ~ }
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| The loader takes every `.so` in the plugin directory and below it, in path order | The `extra` mount needs no special name, and a mount can have its own folders | One flat directory |
| Core refuses to start when any plugin is refused (bad ABI, duplicate node name, not a plugin) | A robot missing a behavior should fail on the bench, not mid-mission | Not specified |
| The plugin directory is `$POSEIDON_PLUGINS`, else `lib/poseidon/plugins` beside `bin/` | No config file yet, and tests point Core at the build tree | Configuration |
| `poseidon-core` loads the plugins, prints the catalog and exits | It is the real loader and registry, so it is also the start of `check-plugins` | A long-running Core |
| Retry and Repeat are one class, as are Inverter and the two Force nodes | Each pair differs by one status | Separate nodes |
| Retry and Repeat run the child again on the next tick, not in the same one | A child that fails instantly cannot spin inside a tick | Not specified |
| `times` counts runs: `Retry times: 3` is three runs in all | One meaning for both nodes | "up to a set number of times" |
| Guard fails while its condition is false | A Fallback can then pick the alternative | Not specified |
| OneShot remembers for the rest of the mission. Stopped midway, it runs again | The node lives as long as the mission | Not specified |
| `plugins/example` is the template to copy, the mounted plugin in CI and the second plugin in the loader tests | A copy of the standard plugin is now refused for its duplicate names | Templates per plugin kind |
| The standard plugin's tests link the engine and load the plugin from its build directory | Timeout and Guard only mean something with the engine stopping the child | A harness over a fake context |

| `from_yaml(text)` and `to_yaml(def)` work on strings. No paths, no files | The same two calls serve a file, a database row and an API upload. Storage is the library feature's job | Import, export and the library together in `core_model` |
| `libs/core_yaml` is its own library and the only user of yaml-cpp | The engine stays free of third-party code (review finding C2) | YAML inside `core_model` |
| The file is `TreeDef` and nothing more: `poseidon`, `tree`, `blackboard`, `root`; a node is `type`, `ports`, `children` | One shape to learn, and the compiler stays the only judge of meaning | Also `kind`, `requires`, `interface`, node ids |
| A composite's settings go under `ports` | Settings are ports since the Forge PR | `memory: true` as a node field |
| A port value is a literal, `$key`, or `~` for unbound. `$$` starts a literal `$` | `~` lets a tree discard an output whose default is a key | `$name`, the rest open |
| A plain scalar is the first of bool, int, float, string that reads it. A quoted scalar is a string. Only `true` and `false` are bools | YAML 1.2 rules, so `on`, `yes` and `no` stay strings | Not specified |
| The writer quotes every string and gives every float a `.` or an exponent | A literal comes back with the type it left with | Round-trips |
| Any field the reader does not know is an error | A typo such as `port:` would silently drop the bindings | Not specified |
| A reader error names the node by the compiler's id, its type and the line: `line 7: node 1 (GoTo): ...` | Reader and compiler errors point at the same node. The compiler has no lines, the reader has no manifests | Compile error format open (X8) |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Repeat forever | A large `times` |
| A node marked unavailable when its keys are missing | The compiler rejects the tree that uses it |
| Manifest versions, `check-plugins` as a named mode | `kForgeAbi` and the catalog printout |
| Tests for `plugins/example`, and the SDK test harness they would show off | The loader tests load it |

**Pain points**

- The engine's `what()` helper is private to `engine.cpp`, and headers live only in `include/`,
  so the loader has its own two catch blocks.
- A plugin whose registration throws halfway leaves its first nodes registered. Harmless
  while Core refuses to start, wrong the day it carries on.
- Guard needs a bool key, and a Condition returns a status. Gating a child on a Condition takes
  a Sequence without memory, so Guard may be the part to delete.
- This session could not start Docker for the toolchain image, so clang-tidy 21 and clang-format 21
  ran only in CI for this change.

| Stable node ids written back to the file (`n12`) | The depth-first index, which moves when the tree is edited |
| `kind`, `requires`, `interface` (feature 9, subtrees) | Each is a bad field |
| Limits on depth, node count and text size (R15) | yaml-cpp's own depth guard |
| A node type version in the file | An old file fails at compile on its ports |

**Pain points**

- A comment in a mission file does not survive load and save.
- The reader cannot say that `speed: "2"` is wrong, only the compiler can, and the compiler has
  no line numbers. Carrying a line on `NodeDef` would fix it and cost a field every client fills.
- `NodeDef` and `Binding` have no `==`, so the round-trip test compares the saved text.
- yaml-cpp reads `010` as octal 8 and accepts a repeated map key. Neither is caught.

## 2026-12-15 Engine: blackboard, compiler, tick cycle

```mermaid
flowchart LR
  io["Io plugins"] -->|"push, any thread"| inbox["Inbox: latest per key"]
  inbox -->|"1 latch"| board["Blackboard"]
  board <-->|"2 tick the tree"| tree["Tree"]
  board -->|"3 send"| io
  tree -->|"4 events"| sink["EventSink"]
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `engine.tick(now)` is steps 1 to 4. The caller owns the clock and the wait | Tests and the simulator run as fast as they like and stay deterministic | A tick source behind an interface |
| One read rule for every key: the value while younger than `max_age_s`, then the failsafe, then unset | Stale telemetry, command grace and failsafe are the same three lines | Grace and failsafe in the I/O stage, clearing in the blackboard (C7) |
| Command keys are not cleared. A slot remembers the tick it was written in, which is what catches a second writer | No clearing step. A command key with `max_age_s: 0` behaves exactly as "cleared every tick" | Clear every tick |
| Telemetry age counts from the tick that latched it | Inputs have no clock to stamp with | Not specified |
| A bad sample (unknown key, command key, wrong type) is a fault at the next tick | `push` never throws into a plugin's thread | Not specified |
| A world key declared by two Ios is an error at startup | No rule to pick a winner yet (R17) | Open |
| Every registered Io is made and run, with empty settings | Installing a plugin is choosing it. No config file yet | Configuration picks |
| A node's id is its depth-first index in the compiled tree | Enough for events until subtrees exist (R8) | Stable ids per definition |
| Sequence and Fallback are one class. `memory` defaults to true | They differ by one status. Without memory a list of waypoints restarts its first leg forever (there is a test) | Two nodes |
| `start` and `stop` are plain calls on the tick thread | The API feature adds the queue when a second thread exists | Queued commands |
| Events are a batch per tick to one `std::function` sink | The smallest thing a recorder or the API can consume | An event sink interface in `core_model` |
| `TreeDef`, the compiler and the composites live in `core_engine`, flat, with no `core_model` | The registry already lives in Forge. A folder per file is a part with no job | Two libraries, a folder per component |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Relaxed write mode, Parallel completion policies | A second command write always fails the node. All children must succeed |
| Per-node tick timing and overrun warnings, fault severity | A fault is a node id and a string |
| Fallback mission when the root fails (feature 8) | The engine goes idle and commands decay to failsafes |
| Mission start and stop events that name the tree | Root status changes. Ids restart per mission and old statuses are not reset |
| Slot origin, mailbox keyed on source and instance (ADR 0002 seams) | One writer per world key |
| Batches latched atomically, a tick-synchronous input (R10) | An Io that pushes from `send` is already synchronous |

**Pain points**

- Port lookup is by name on every `ctx.get`, a linear scan. Typed port handles (X1) would fix
  this and the typo-at-first-tick problem.
- Events raised by `stop()` between ticks wait for the next tick to reach the sink.
- `on_stop` must not write a command key: it runs in the tick that already wrote it, or between
  ticks, and the write is refused as a second writer. Stopping is the failsafe's job.
- A node's `stop` cannot tell "my parent finished" from "my parent was preempted".

## 2026-12-15 Plugin contracts and types (Forge)

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| One `Node` contract (`tick`, `stop`). `Action` and `Condition` are thin adapters over it; a decorator or composite is a `Node` that calls `ctx.tick_child` | The engine ticks one thing, and composites need no private API | Three separate contracts |
| The engine, not the parent, stops a Running child that was not ticked again | Decorators and composites cannot forget to stop a child | Not specified |
| Node settings such as Sequence `memory` are ordinary input ports | One mechanism for literals, keys and the catalog | Settings beside ports |
| A node reaches world-scope keys through a port whose default is a `$key` reference | The default is both the requirement declaration and the access path, and a tree can rebind it, for example to a peer's position | A `requires` list |
| One `Io` contract for input, output or both | The simulator and a HoloOcean bridge are both; an input-only plugin ignores `send` | Separate Input and Output kinds |
| Types are bool, int, float, string and `vec` (`list<float>`). The only conversion is int to float | Enough for positions and areas tonight | Eight scalars, parametric containers, named structs |
| Ports are named by string and the manifest is written by hand beside the class | No reflection or macro layer to own yet. The cost: a port name typo in `ctx.get` is found at the first tick, not at compile time | Typed port members that generate the manifest (review finding X1) |
| A key has one `max_age_s`: older telemetry reads as unset, an older command becomes its failsafe | One number is both the staleness limit and the grace period (review finding R4). The engine enforces it in feature 2 | A grace period on commands only |
| A plugin exports two C symbols through `POSEIDON_PLUGIN`: the ABI number and the registration function | The Core can refuse a stale plugin before running its code | Same |

**Not built yet**

| Missing | Until then |
| --- | --- |
| `id`, `time`, `duration` and `enum` scalars, and `optional<T>` (ADR 0002 item 5 puts `optional`, `id` and `time` in v1) | Durations are float seconds, enums are strings, an absent input is a null from `ctx.input` |
| Named structs, `list<T>` beyond float, `set`, `map`, `expected` | `vec` |
| A version on each manifest, and versioned type names | `kForgeAbi` guards the whole plugin. An old tree against a changed node fails at compile on its ports |
| A timestamp a node can read for an input, so it can judge age itself | The engine drops values older than `max_age_s` |
| Units, range and writable as port and key metadata | The description string |
| Collection ports, source filters and slot origin (ADR 0002 seams) | Nothing: a port holds one value |

**Pain points**

- `cppcoreguidelines-*` treats every interface as a rule-of-five violation and every literal as
  a magic number. Relaxed both in `.clang-tidy`; magic numbers are now unchecked everywhere.
- `-Wextra` with warnings as errors rejects designated initializers that omit a field, so
  in-tree manifests spell out every field. `in`, `out`, `telemetry` and `command` keep that short.
- clang-tidy 21 flags `std::move` in a template that builds a manifest as an unused copy, so
  the helper is `make<T>` and the manifest is written out.
