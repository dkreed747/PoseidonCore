# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it.

## Values in a file and on the command line

| Question | Taken | The other way |
| --- | --- | --- |
| A struct written in part by `set`: `set demo 4 'target={north: 70}'` | The fields left out take the type's defaults, as in a file: east and depth go to 0. The help says so (#115) | Merge into what the node has now, which a file cannot mean |
| A point's field left out | 0, the type's default: `target: {}` is the origin and passes "is required" | Refuse a point not written in full, which needs a "required" marker |
| A string that reads as a number | Quoted, as in a file: `label='"5"'`. The refusal says so | Guess from the port's type |
| `nan` and `inf` | `.nan` and `.inf`, as YAML has them. `nan` is a string | Read both spellings |
| Duration text | A whole count and a unit: `90s`, `1500ms`, `2h`. Units ns, us, ms, s, min, h. No `1.5s` | Decimals, or ISO 8601 `PT90S` |
| A bare number for a duration | Refused, and told how | Read as seconds |
| Time text | UTC only, RFC 3339 with `Z`, from 1677-09-21 to 2262-04-11 | Offsets such as `+01:00` |
| File format number | Stays `poseidon: 1`, though `vec` stopped reading | `poseidon: 2`, which refuses every older file |
| A typed id, time or duration after a round trip | `to_yaml` writes it as text, and it reads back as a string until compile | Tags in the file: `!duration 90s` |
| The CLI links `core_yaml` and yaml-cpp | No second literal parser | A client free of the Core's libraries |

## The mission library

| Question | Taken | The other way |
| --- | --- | --- |
| Hash of a mission | 64 bits, FNV-1a, as for a type. Good against accidents only: someone who may save can make two missions with one hash | SHA-256, 32 bytes wherever a mission is named. To decide before a hash is signed (#56) or a peer starts by one: changing it renames every saved revision |
| Where revisions are kept | `library/` in the `state` folder. Without `state` the files are in memory only, and a client's save is refused | A setting and a volume of its own |
| A hand-written file against what a client saved over it | What was saved is the newest until the file changes, and the log says so at every start | The file wins at every start, which undoes the save |
| A file that did not change, but uses a subtree a client saved since | Saved again at the next start with the new subtree, as its bare name means the newest | The mission keeps the subtree it had |
| Size of a save | 64 KiB of text, for the tick thread compiles it. A hand-written file may be 1 MiB | 1 MiB for both, once the API has a thread (#32) |
| Names of saved trees | 1 to 64 letters, digits, `_` and `-`. A file with another name is reported and left out | Any text, with a rule to write it as a file name |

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

## The wire

| Question | Taken | The other way |
| --- | --- | --- |
| Time and duration | Nanoseconds, `time_ns` and `duration_ns`, as `Value` holds them. A time is a 9 or 10 byte varint | Milliseconds, about 6 bytes, which rounds a typed value. Matters on an acoustic link |
| Text forms | An enum, a time, a duration and an id also take a `string_value`, as a file writes them | The ordinal and the number only |
| A struct field sent as nothing | Its default, unless it is an optional. Fields left off the end take their defaults | Refuse a short struct, so every client sends every field |
| A literal for a port no node has | Held as nothing, and the compiler says "no port" or "unknown node type" | A refusal of its own at the API |
| The reply cache | 64 replies, the oldest goes first, no expiry by age (#58) | 256 replies for 10 minutes |

## The platform

| Question | Taken | The other way |
| --- | --- | --- |
| Who owns the 1 s age and the failsafes of a command | The domain (`uuv::kMaxAge`). Behaviors rely on "stop writing and the vehicle stops" | Each Io chooses, and behaviors cannot rely on it |
| An upper limit on speed | None in the Core: `speed=1e3` is accepted and the simulator clamps to its `max_speed` | A limit on `autopilot.speed`, with the constraints (#111) |
| Track cells | Int and float only. A bool, a string or a nested struct is refused at startup | Write any value as text and leave CSV quoting to the reader |
| Track without the `track` setting | Time and behavior only, and the Core says so | Refuse to fly |
| The simulator's `current` | `[north, east]`, a list of two | A velocity type, when a second thing needs one |
| The HoloOcean bridge's JSON | `"start": [north, east, depth]` stays a list: the bridge is Python and reads no Forge type | A second reader of type descriptions for one field |
