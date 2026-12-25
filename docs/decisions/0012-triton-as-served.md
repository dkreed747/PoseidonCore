# ADR 0012: Triton as served: one file, answered between ticks, one holder of control

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

ADR 0008 replaced row 7 and ADR 0003 rows 15 to 18. ADR 0005 replaces row 11 when it is built.

```mermaid
sequenceDiagram
  participant CL as Client process
  participant A as API thread
  participant T as Tick thread
  CL->>A: execution/start, library ID 5
  A->>T: compiled, an order for the next tick
  Note over T: engine.start, then the tick
  T->>CL: status/events: MissionChanged RUNNING, then the new tree's node statuses
  T->>CL: status/summary, at once and then every second
  T->>A: the outcome and the new snapshot
  A-->>CL: OK, APPLIED
```

## The messages

| # | Decision | Why |
| --- | --- | --- |
| 1 | Triton is one file, `libs/triton/proto/poseidon/triton/v1/triton.proto` | The package name is what the wire sees, so splitting the file later breaks nobody |
| 2 | A field that is planned and not served is a `reserved` number | Adding it later is an addition, never a renumbering |
| 3 | Every enum value starts with its enum's name: `NODE_KIND_SUBTREE`, `RESULT_CODE_OK` | Protobuf enum values share the package's scope, so a bare `FAILED` can be used once |
| 4 | A node on the wire is named by its path, `8/3` (ADR 0005, row 26). Empty means "no node" | `active_node` must tell "nothing runs" from "the root runs", and a fault can name no node |
| 5 | A mission change to `RUNNING`, or with cause `FALLBACK`, voids every node status a reader holds and comes before the new tree's first status. So does a gap in the sequence numbers | Statuses restart with every tree |
| 6 | The tests read the file's own descriptors: header first, a reply for every request, enum values prefixed, 0 unspecified, summary tags of one byte | They hold for a later addition without being edited |
| 25 | `catalog/identity` has no number for the schema. `schema_revision`, field 6, is gone, and a client built with it reads 0 | Nothing read it, and PRs that changed the schema queued to count it up. A hash of `triton.proto` in its place was built and tried (#381): it worked, and nothing would read that either. It can come back with its first reader |
| 35 | The API only grows, and a test holds it (#618). `libs/triton/tests/api_record.txt` has a line for each field, enum value and operation of the last release, and each must still be there, with no smaller limit. An addition needs no line until it is released. Before 1.0.0 a break that is meant changes its line, and from 1.0.0 on lines are only added. The record has no place for a type inside a message or a map, so another test refuses them. For a release, `api_now.txt` in the build folder is the new record | `buf breaking` 1.76 was tried first. It lets another operation key and a smaller limit pass, as both are options of a message, so it would need a second test with a record of its own |

## The server

| # | Decision | Why |
| --- | --- | --- |
| 7 | ADR 0008: the Api has a thread, and what a request asks of the engine is an order that `api.apply(engine)` takes before a tick | A compile or a disk write cost the tick its period |
| 8 | A tick takes one start, stop or live edit. `MissionChanged` is written where the engine's `PhaseChanged` event sits | One tick's events then belong to one command: the old tree's last statuses before it, the new tree's first after |
| 9 | Stops go first, then control, then the rest as they arrive. A read passes a command that waits for the tick | With edits ahead of it, a stop waited a tick per edit: 4 s behind 40 |
| 10 | The Api's record of the mission is the `Summary` message it publishes | One struct is the state, the reply to `execution/state` and the publication |
| 11 | A library ID is the tree's place in name order when the Core starts, counted from 1. What is saved later gets the next number | Nothing shifts while the Core runs |
| 12 | Start policy: refuse while busy. The same mission again, with the same arguments, is `NO_EFFECT`, and with others it is refused as busy. The fallback tree does not block a start, and a stop ends it | The engine can replace, and nothing asks for it yet |
| 13 | `boot` is the Unix time the Core started | It differs after a restart with no file to keep. It goes backwards if the clock does |
| 14 | Identity is `core: { id, name }` in the platform file, and the Core will not serve without it. Zenoh is configured by the file `$ZENOH_CONFIG` names | No platform reports an identity yet. Endpoints, mode and scouting are a deployment's business |
| 26 | Every reply has a largest size, `reply_max`, beside the largest request in the label of its operation. One function holds them all, where a reply is sent: a long error ends with how many more there are, and `UNSUPPORTED` says that any other reply is too large | A limit for each kind of error, as the YAML reader has, would have left every later one to remember it. What the errors take in memory is another matter: each repeats the whole path of its node, so `expand` counts them in the 4 MiB it has for keys, ports and paths. `compile` sees only what `expand` let through, and needs no count of its own |
| 27 | **D** Dec 23. `blackboard/read` gives what the vehicle's keys hold when a client asks, and the Core publishes no value. The client sets the rate by how often it asks | A publication at a rate that each client names needs a list of who follows what, an end for a client that has gone, and sends into a slow link what nobody waits for. A read needs none of that, and its label has its largest size (ADR 0020, row 15) |
| 28 | Each tick leaves the API every value of the world with its age: pointers to what the blackboard stores, no copy | All values of a reply are of one tick, and a read never waits for one. The tick pays 0.3 µs for 14 keys and 10 µs for 1,000 |
| 29 | A value goes with its key and its age, `KeyValue`. A key that a node could not read now has no value, and still says how old the last one is | "No battery for 40 s" is not "never had one", nor an optional that holds nothing. The record of a failure sends the same message |
| 30 | `catalog/keys` lists the vehicle's keys with their types. A mission's own keys are in neither operation | A value has no field names, so a reader needs its type once, and the list stays the same until a restart. The keys of a mission change with each start |
| 31 | `execution/failure` gives the record of the last failure (ADR 0022, rows 14e to 14g). It lists the keys it has with their types, a mission's own and another robot's too | Those keys are in no other operation, and by the time somebody asks, another mission may fly |
| 32 | No TCP link of the Core lingers when it closes. Zenoh 1.10.2 asks for a linger of 10 s (`SO_LINGER`), and the Core's own `setsockopt` leaves it out. That holds for the whole process: for the links between robots too, and a plugin that sets `SO_LINGER` is told it worked and gets none. It goes with the first Zenoh release that has [the same fix](https://github.com/eclipse-zenoh/zenoh/pull/2934): #520 | With the linger, `close()` on the link of a client that has stopped reading held a Zenoh thread for 10 s. When that was the only `net` thread, a new client's stop waited as long (#513). Zenoh has no setting for it. More `net` threads hid it and left up to 11 threads standing. A patched Zenoh needs Rust builds for two machines in place of a released library. The price: a reply still on its way when the Core ends in a container can be lost, as `docker stop` takes the network away at once. A 700 KB reply at 4 Mbit/s was, and with the linger it arrived. A stop matters more |
| 33 | `tree/get` with `fallback` gives the fallback tree, in the shape of a mission. The Core makes that reply once, at its start, from the files that the tree is made of | A client could name the nodes of `execution/state` and not say what they are, so a live view went blank just when a mission had failed (#487). An operation of its own, or the tree in `execution/state`, would repeat it to every client that asks for the state. As library ID 0 it would answer a client that forgot the ID. Made on request it would show a subtree as the library has it now, and what is saved over a file does not change the tree that flies |
| 34 | `library/check` answers as `library/save` would to a mission file, and keeps nothing (#486). It is a read, so nobody has to hold control. It is one function with the save, up to the disk. A full mission, 10,000 nodes with its subtrees written out, took 0.5 s in a debug build, as its save does | A builder of missions, such as Poseidon C2, asks after each change. Its own copy of the rules would drift from the Core's. A field `only_check` in `SaveTreeRequest` needs control, or an exception from it. An answer that also says whether there is control and room on the disk is old by the time of the save, which says it itself |

## Control and edits

| # | Decision | Why |
| --- | --- | --- |
| 15 | One operation, `authority/control`, with one field: who should hold control. Take, pass and give up are the same request. `authority/renew` only says that the holder is there | One handler and one event cover all three. Any request of the holder renews its lease, so most clients never send the other |
| 16 | Who asks is a name in the request header, looked up in the Core's authority file. Nothing is signed | ADR 0003. Control here stops accidents between honest stations, not an attacker (#56) |
| 17 | Who may take control and when: `Authority`, a class without a clock or a network. The holder is heard when its request arrives, not when it is answered | The API thread may have been busy for longer than a lease, and that must not cost the holder its control. Nor must a Core that stood still, as a paused container does: it counts the holder as heard when it goes on |
| 18 | Nobody holds control after boot, and then nobody commands before it takes control | **D** ADR 0003 S1: to command is a deliberate act |
| 19 | **D** `execution/stop` is never refused. It needs no header: an empty payload stops, and so does one too large or unreadable | There is always a way to stop the mission. The robot itself is stopped at the platform (ADR 0006). One that comes late through other robots: ADR 0020 row 25 |
| 20 | The check is one line in the request pipeline, on the operations declared as a command: `tree/edit`, `library/save`, `library/delete`, `library/clean` and `execution/start` | An operation added later is guarded by how it is declared, not by remembering to check |
| 21 | A change of control, a lapse of its lease and the return of its holder are a `ControlChanged` event. The summary has the holder and the lease | ADR 0003: whoever may take over must see that it can. A name is a few bytes |
| 22 | `tree/edit` names the revision it was made against, `base_revision`, a field of `EditTreeRequest`. Any other gets `STALE_REVISION` with the latest, and changes nothing | Two clients cannot overwrite each other. A number is given once: when a save drops edits, the mission is at 1 again, and its next edit gets the number after the last one ever given |
| 23 | The Core remembers its last replies to `tree/edit`, `library/save`, `library/delete`, `library/clean`, `execution/start` and `authority/control` that were no refusal, by principal, request ID and key: 64 and 1 MiB at most. Not to `execution/stop`: to stop again is the safe side | A retry after a lost reply got `STALE_REVISION`, read again and applied the edit twice |
| 24 | The test is two processes: `api_tests` spawns the Core and is its client, on `tcp/127.0.0.1:17447` with scouting off | The real binary and the real transport, with no container |

## Revisit when

- To ask for a value costs a slow link too much (row 27): one key is two frames of sound each way (ADR 0020), and a publication would save the way there.
- Many clients watch one Core. With 20 that ask ten times a second, 5 of 2,000 requests got `BUSY`, the slowest answer took 4.7 ms, and no tick was late.

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 23: 64 replies and 1 MiB, the oldest goes first, none goes by age, and a refusal is not kept.

These are new, each one **D**:

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | Time and duration | Nanoseconds, `time_ns` and `duration_ns`, as `Value` holds them. A time is a 9 or 10 byte varint | Milliseconds, about 6 bytes, which rounds a typed value. Matters on an acoustic link |
| S2 | Text forms | An enum, a time, a duration and an id also take a `string_value`, as a file writes them | The ordinal and the number only |
| S3 | A struct field sent as nothing | Its default, unless it is an optional. Fields left off the end take their defaults | Refuse a short struct, so every client sends every field |
| S4 | A literal for a port no node has | Held as nothing, and the compiler says "no port" or "unknown node type" | A refusal of its own at the API |
| S5 | Size of a request | The most bytes are in a label on it in `triton.proto`: 1 MiB for an edit, 64 KiB of text for a save, 256 for the rest. A start may be as large as a save since #31, as its arguments can be a list of points: Devon confirmed the 256 for it and has not seen this one. The Core refuses a larger one unread | One limit for all |
| S6 | A message larger than 16 MiB | Zenoh drops it, so its sender times out with no answer. Before, the Core held up to 1 GiB of it | An answer, and the memory |
| S7 | A client that stops reading its replies | Its link is closed after half of `watchdog_seconds`, so 1 s by default, and 5 s at most, whatever the Zenoh configuration file says. A slow link pays for it: with 1 s, the 790 KB of a 9,000 node mission arrive at 4 Mbit/s and not at 2 | Zenoh's own 5 s, in which nobody else gets a reply and the watchdog ends the Core |
| S8 | A robot's `name` | UTF-8 text of 1 to 64 bytes without control characters, so `AUV 1` is a name. The Core refuses any other at the start | The rule of tree names, which needs no quotes after `--core` and refuses `AUV 1` |
