# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it.

## Values in a file and on the command line

| Question | Taken | The other way |
| --- | --- | --- |
| A point's field left out | 0, the type's default: `target: {}` is the origin and passes "is required" | Refuse a point not written in full, which needs a "required" marker |
| A string that reads as a number | Quoted, as in a file: `label='"5"'`. The refusal says so | Guess from the port's type |
| `nan` and `inf` | `.nan` and `.inf`, as YAML has them. `nan` is a string | Read both spellings |
| Duration text | A whole count and a unit: `90s`, `1500ms`, `2h`. Units ns, us, ms, s, min, h. No `1.5s` | Decimals, or ISO 8601 `PT90S` |
| A bare number for a duration | Refused, and told how | Read as seconds |
| Time text | UTC only, RFC 3339 with `Z`, from 1677-09-21 to 2262-04-11 | Offsets such as `+01:00` |
| File format number | Stays `poseidon: 1`, though `vec` stopped reading | `poseidon: 2`, which refuses every older file |
| A typed id, time or duration after a round trip | `to_yaml` writes it as text, and it reads back as a string until compile | Tags in the file: `!duration 90s` |
| Which commands name the Core they acted on | All that change something, `set`, `insert`, `remove` and `save` too. A script that matched `stopped` at the start of a line now meets `auv1: stopped` | Only `start`, `stop`, `take`, `pass` and `release`, as #233 lists |
| The CLI links `core_yaml` and yaml-cpp | No second literal parser | A client free of the Core's libraries |

## The mission library

| Question | Taken | The other way |
| --- | --- | --- |
| Where revisions are kept | `library/` in the `state` folder. Without `state` the files are in memory only, and a client's save is refused | A setting and a volume of its own |
| A hand-written file against what a client saved over it | What was saved is the newest until the file changes, and the log says so at every start | The file wins at every start, which undoes the save |
| A file that did not change, but uses a subtree a client saved since | Saved again at the next start with the new subtree, as its bare name means the newest | The mission keeps the subtree it had |
| Size of a save | 64 KiB of text, and as much with its aliases and pins written out, for every start reads it. A hand-written file may be 1 MiB | 1 MiB for both, which compiles for a second and more |
| Size of a mission with its subtrees written out | 10,000 nodes, 100 levels and about 4 MiB of keys, port bindings and node paths, when it is loaded and after an edit. One edit adds at most as much | Nodes only: a few lines then take gigabytes |
| What a delete removes | A name with its revisions and their edits, but for a revision another tree is pinned to. It is refused while one of them flies, and while a hand-written file has the name or uses it | One revision by its hash, or a delete that takes the hand-written file too |
| A hand-written file that is gone at a start | Its bare name means nothing and nothing is erased: the revisions start by `name@hash`, and the name is back with the file. The log says so at every start | The revisions go with the file, which on a folder that was not mounted loses what clients saved |
| Revisions that are kept | 256 over all names. The oldest that nothing needs goes when another is saved, whose reply names it, and a save is refused if all are needed | A limit for each name, which does not bound the disk |
| What `poseidon trees` lists | The newest of each name, how many older ones it has, and how many revisions have no name. `--all` lists every revision, and says which is the newest, the hand-written file's and edited | Every revision always |
| Missions with edits that are kept at once | 16, each of which may take several MiB, and up to 32 with those that were edited in flight, so the mission that flies takes an edit however many were edited on the ground. An edit of one more is refused, and the refusal names the 16 and how to drop the edits of one. A mission that was only read is not kept: it is made again when asked for | A limit in bytes over all of them, which a person cannot foresee |
| Names of saved trees | 1 to 64 letters, digits, `_` and `-`. A file with another name is reported and left out | Any text, with a rule to write it as a file name |

## Control nodes

| Question | Taken | The other way |
| --- | --- | --- |
| How a `Parallel` is told "any" or "some" | A count: `successes: 1` is any, `successes: 2` is two, left out is all | A mode by name, or a list of the children that must succeed |
| A `successes` above the number of children that comes from a key, which the compiler cannot see | The node fails at that tick, with a fault that has both numbers | Read as all |
| Two children end in one tick, and the first decides it | The rest are not ticked in that tick | Every child is ticked, then the results are counted |
| How a `Parallel` is told to end on a failure | A count, `failures`, beside `successes`. One it cannot reach changes nothing | A child marked as the one that ends it |
| A branch that preempts writes a command that the node it preempts still has | It takes the command over, and that node is stopped in the same tick (ADR 0009, row 10f). So "battery low, drive home" flies | Refused like any second writer: the branch fails, or starts to drive a tick later |
| A child of a `Parallel` ends in the tick in which another first writes its command | Refused in that tick, taken from the next one on, whichever child is listed first | Taken at once, but only by a child listed after the one that ends |

## Progress

| Question | Taken | The other way |
| --- | --- | --- |
| A running action's `State` when an edit changes its ports | Kept, so a survey goes on at its line when only its speed changed. The author checks the line still exists | Cleared, so a survey starts at line 1 for any edit |
| Steps to run again after a recovery | `repeat_on_resume: true` on the `Sequence` or `Fallback` around them. The default goes past them | A mark on each step |
| A `Fallback`, `Retry` or `Timeout` that gave up and failed the mission | Has all its tries or time again when the mission resumes | Fails at once, until the mission's own tries are spent |
| A `OneShot` whose child failed, and so failed the mission | Fails again at once each time the mission resumes: once means never twice, for a payload that may have dropped. A `Fallback` around it goes on without it | A failed child runs again when the mission resumes |
| A child that a `Fallback` gave up on | Starts afresh when the mission resumes. Only the last one, on which the `Fallback` failed, goes on where it was | All go on where they were |

## Types

| Question | Taken | The other way |
| --- | --- | --- |
| Hash size | 64 bits, FNV-1a, `fixed64` on the wire. Good against accidents only | 32 bits: 4 bytes less wherever it repeats, a clash among a few thousand types likelier |
| How a float default is spelled in what the hash covers | As `std::format` writes the shortest text that reads back. Every Core is this C++. A client in another language that computes the hash must spell floats the same way | Pin a spelling of our own before a second implementation exists |
| An int too large for its C++ integer | Refused at compile, with the range. `Type` carries the range, but it is no part of what a type is: not in `==`, the hash or the wire. So `In<int>` still binds to any int key, and a value too large there is a fault at the read. A type a file names has no range, as `int` has none: a struct's int fields there take all 64 bits | The range is part of the type: a key's width must match its port's, and the wire carries it |
| A default that is another each time: `Time made = now()` | Described once per plugin. Two plugins that share the struct disagree, and the second is refused | Refuse such a struct, which Forge cannot detect |
| A default that cannot be carried: an enum value its line leaves out | The plugin is refused at load, naming the field | Carry nothing as the default |
| An optional field with a C++ default: `std::optional<double> error = 0.5` | Left out it is 0.5, written `~` it is nothing | Left out is always nothing |
| A check | A function over `Value`, compared by pointer, asked before any node exists | Over `T`, or declarative min and max the catalog can show (#117) |
| `registry.add<T>` makes one `T` at load | Yes. A constructor with side effects keeps a manifest by hand | A static port list beside the class, written twice |

## How fresh a value is

| Question | Taken | The other way |
| --- | --- | --- |
| Unbound or never written | A fourth field on a sample, `bound`: both have no value, no age and no tick | A key's name on the sample, or a question of its own to the port |
| The age of what nobody wrote | Infinity, so `age < 2` is false | An optional, whose `nullopt < 2` is true in C++ |
| A command key that a node reads after it was released | Nothing. By age it still has the age and tick of its last write, like telemetry. After a stop it counts as never written | What the platform does instead, which only its Io knows |
| A literal | Age 0, tick 1: always fresh, and new once | Never written, so a node that waits for a new value never takes it |
| `sample` on a port that needs a value | A null `value`, no fault | Throws, as a plain read does |

## Testing a node

| Question | Taken | The other way |
| --- | --- | --- |
| A port that is a key by default, not set by the test | No value, so a node that needs it fails with a fault, as in the Core. A test of `MoveToWaypoint` sets the position and the heading too, not the target alone | 0, so a test sets less and a node that forgot its telemetry passes |
| `get` on an output that the last tick did not write | Throws, and `wrote` asks. To stop a vehicle a node stops writing, so a test must see that | The last value ever written |
| `resume` on a node that is `Running` | No `on_stop`, as when the Core dies. For a mission that failed around the node, the test calls `stop` first | It stops the node, and a crash cannot be tested |
| `resume` on a node that had succeeded | The next tick starts a new run, as under `repeat_on_resume` | It throws, as the Core does not tick a finished node again without that setting |
| Inputs after `resume` | They keep their values, as if written again just before the next tick | None has a value, as in a Core that has just started, and each test sets them again |

## Authority

ADR 0003 has the rules. It leaves these open. Asked on Dec 22.

| Question | Taken | The other way |
| --- | --- | --- |
| Nobody holds control, as after a restart | An operator takes control before it commands, and the refusal says so | The first command takes control, or every operator commands until one takes it |
| The holder has gone silent | Any operator may take control. A `succession` in the file narrows the operators to those it names. A supervisor always may, also after another supervisor | Only those the file names, and a file that names no successor and no supervisor is refused |
| A file that leaves nobody to take over from one of its principals | Refused, unless that is the only one that may command. Else a silent holder locks everyone out until a restart | Taken as written |
| The silent holder comes back, and nobody took control | It has control as before: any request of its own renews the lease (ADR 0020 row 13) | It takes control again, so the CLI, which ends after each command, would ask every 10 s |
| Who saves a mission | The holder of control, as for an edit | Any operator, at any time |
| The length of a lease | 3 s to 1 h, 10 s if left out. A client renews with each summary, one a second | No limits |

## The wire

| Question | Taken | The other way |
| --- | --- | --- |
| Time and duration | Nanoseconds, `time_ns` and `duration_ns`, as `Value` holds them. A time is a 9 or 10 byte varint | Milliseconds, about 6 bytes, which rounds a typed value. Matters on an acoustic link |
| Text forms | An enum, a time, a duration and an id also take a `string_value`, as a file writes them | The ordinal and the number only |
| A struct field sent as nothing | Its default, unless it is an optional. Fields left off the end take their defaults | Refuse a short struct, so every client sends every field |
| A literal for a port no node has | Held as nothing, and the compiler says "no port" or "unknown node type" | A refusal of its own at the API |
| Size of a request | The most bytes are in a label on it in `triton.proto`: 1 MiB for an edit, 64 KiB of text for a save, 256 for the rest. The Core refuses a larger one unread | One limit for all |
| A message larger than 16 MiB | Zenoh drops it, so its sender times out with no answer. Before, the Core held up to 1 GiB of it | An answer, and the memory |
| A client that stops reading its replies | Its link is closed after half of `watchdog_seconds`, so 1 s by default, and 5 s at most, whatever the Zenoh configuration file says. A slow link pays for it: with 1 s, the 790 KB of a 9,000 node mission arrive at 4 Mbit/s and not at 2 | Zenoh's own 5 s, in which nobody else gets a reply and the watchdog ends the Core |
| Patience with the API thread | Five times `watchdog_seconds`: a slow disk must not end a flight that can still be stopped | The same as the tick, or no limit |
| Patience with a Core that closes | The same five times, 10 s by default, once the vehicle is told that nobody commands. `docker stop` waits 10 s too, unless told otherwise, and then kills | The save is given up at once |
| A robot's `name` | UTF-8 text of 1 to 64 bytes without control characters, so `AUV 1` is a name. The Core refuses any other at the start | The rule of tree names, which needs no quotes after `--core` and refuses `AUV 1` |
| The reply cache | 64 replies and 1 MiB, the oldest goes first, no expiry by age. No refusal is in it, so none pushes a reply out | 256 replies for 10 minutes |

## The platform

| Question | Taken | The other way |
| --- | --- | --- |
| Who owns the 1 s age of a command | The domain (`marine::kMaxAge`) | Each Io chooses, and a behavior does not know how often it must write |
| What `sim` and `holoocean` do when only some of their commands are commanded | Each is safe on its own: a heading without a speed turns a vehicle that can turn on the spot, a speed without a depth drives at the surface | One command missing makes the whole vehicle stop |
| A setpoint that is not a number | Counts as not commanded, so a depth of `nan` surfaces. Both Ios | Hold the depth the vehicle has |
| A command written in the last tick of a mission | Sent once, in that tick | Never sent, as nothing flies after it. A drop as the last step of a mission would be lost |
| An upper limit on speed | None in the Core: `speed=1e3` is accepted and the simulator clamps to its `max_speed` | A limit on `autopilot.speed`, with the constraints (#111) |
| A headless flight for an `Io` with a thread | `core: { real_time: true }` in the platform file, beside the `Io` that needs it. | A flag on the command line, or an `Io` that says so of itself |
| Track cells | Int, float and bool, which is 0 or 1, also inside nested structs. A string, a list or an optional is refused at startup | Write any value as text and leave CSV quoting to the reader |
| A tracked key without a value, or past its max age | Empty cells, in a row for every tick: what a node could read then | Start the rows when every key has a value, and keep the last value for good |
| Track without the `track` setting | Time and behavior only, and the Core says so | Refuse to fly |
| A payload that fails on a survey leg | The leg fails, and so the mission: `failures: 1`. A `Retry` around `RunPayload` tries the payload again first | The leg goes on without it, and a fault says so |
| How long a payload may be off | 5 s, the port `within` of `RunPayload` | Each Io says how long its payload takes |
| `BatteryAboveReserve` without a `reserve` | Refused | 0, as in `PlatformReady`: a guard that says nothing until the battery is flat |
| A depth band with neither end | Refused | It always holds, and guards nothing |
| A depth band with an end above the surface, such as `deepest: -20` | Refused, for depth is positive down | Taken, and the mission fails at once |
| A depth band whose ends are equal | Refused, as one upside down is | Taken, and no vehicle holds it |
| At an end of the depth band, and at the reserve | The band holds. The reserve is breached, as in `PlatformReady` | The vehicle must be deeper than `shallowest` and shallower than `deepest` |
| A behavior's `depth` left out, underwater | Refused: `port 'depth' is required`. A dive or a surfacing is always written | 0, the surface, which brings a submerged vehicle up without a word, or the depth it has, which needs state in each behavior |
| Which of two plugins that clash on a name is refused | The second in path order, the plugin folder's own files before those in folders below it, so a mounted plugin is blamed and not a shipped one. The Core does not start either way, and names both files | Refuse both, though most often only one has to change |
| What `plugins` in the platform file may be | The name of a directory beside the default one, so one file serves the image and a build tree | A path, which loads libraries from anywhere and differs between the two |
| `plugins` in the platform file and `POSEIDON_PLUGINS` both given | The variable says where the default directory is, the file which one beside it is loaded. The Core prints it | Refuse to start when they differ |
| `geo_origin` left out | No `nav.geo_position`, and a node that reads it fails | Latitude 0, longitude 0, which reads as a real place |
| Local to geo | A flat frame on the WGS 84 ellipsoid: about 9 m off at 10 km from an origin at 45 degrees | A geodesy library in the toolchain image, once a mission is longer |
| Noise on a detector's report | None, and no setting for it. A behavior that needs noise to be proven is the time to add it | A setting, metres of error drawn from the target's seed |
| How many contacts a detector reports | One, the nearest: `detector.contact` is a `marine.Contact`, which a port takes as it is | A list of all in sight, which every reader has to pick from |
| A contact's `id` | A number of the reporter's own, 32 bits. Two scouts may number one ship differently, and the reader decides whether two reports are one | A UUID: 16 bytes, more than half of a 32-byte acoustic frame, and two scouts still cannot agree on it |
| When a contact was seen | Not in `marine.Contact`, though #170 lists it. The key has an age, and a link's frame carries it. A node may not read a wall clock to compare with, two robots' clocks can disagree, and with it a contact would not fit a 32-byte acoustic frame | A `seen` in wall time |
| A contact's course and speed | Always there. A detector that does not know them must report 0 | Optional, so a vessel seen once does not read as lying still, and every reader handles their absence |
| The simulated target's clock | The computers' wall clock when the target has a `starts`, else the Core's own time | Wall time always, and then no flight repeats |
| The simulator's `current` | `[north, east]`, a list of two | A `marine.Velocity2D`, the type of `nav.current`, which changes every platform file |
| A current too strong for a behavior's speed | One fault in a run, and the behavior drives on into it: a tide turns, and the fallback tree would meet the same current | It fails at once |
| A turn by a vehicle that can turn on the spot | It swings round without stopping, as wide as its speed makes it: 9 m at 1.5 m/s and 10 degrees/s. It slows down only for a near point | It stops and turns on the spot, which stays on the line and spends the time standing |
| How near a depth counts as there | Within 1 m, or `radius` if that is less. No port for it | A `depth_tolerance` port |
| A `Loiter` circle tighter than the vehicle can turn | It fails, with a fault that has both numbers | It flies the tightest circle it can |
| A platform that does not know the current | Leaves `nav.current` out, and behaviors take still water without a word | Every platform must report one, 0 if it cannot tell |
| The HoloOcean bridge's JSON | `"start": [north, east, depth]` stays a list: the bridge is Python and reads no Forge type | A second reader of type descriptions for one field |

## Links

| Question | Taken | The other way |
| --- | --- | --- |
| Where a robot's links stand in the platform file | Under `links`, by name, each with its `type` | At the top beside the Ios, where a link and an Io could have one name |
| Links in a headless flight | Stay closed, and the Core says so. Such a flight mostly runs as fast as the machine can, and with `real_time` it is for the bench | Open when `real_time` is set |
| A Core with links and no `state` folder | Will not start, once values travel (#50): without a count of its starts its newest values can be taken for old | Take the run number from the clock, which a robot without one gets wrong |
