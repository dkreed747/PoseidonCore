# ADR 0015: The CLI is a table of commands over a client library

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

| # | Decision | Why |
| --- | --- | --- |
| 1 | `libs/triton_zenoh` is the client half only: discovery, the request header, timeouts, retries. The CLI and `api_tests` are built on it. `Client` takes the principal's name and touches no disk | The test's client code moved, it was not copied |
| 2 | A command is a function and one row of `kCommands` in `main.cpp` | Adding an operation is two small additions. No parser library |
| 3 | Every command first asks `poseidon/*/v1/catalog/identity`, then uses literal keys under the prefix of the Core it found | The only wildcard is on a read. `--core` is needed only when several Cores answer |
| 4 | Discovery returns at the first answer and gives up after 5 s | A lone Core answers in a tick. A query to a Core that has not declared its keys returns at once with nothing, so discovery polls |
| 5 | `start --watch` subscribes, then starts, and follows the events to the mission's end. Exit 0 only for a success | No event is missed, and a script can wait on a mission |
| 6 | Who asks is a name, `--as` or `$POSEIDON_AS` (ADR 0003). Without one a command reads and stops. A console that watches renews its lease for as long as it runs | A name is the same in every run, with no file to keep, and a stop never waits on one |
| 7 | An edit command reads the mission, then edits against that revision. Stale: it reads again, three times at most | Node IDs survive edits, so `remove demo 7` means the same node whoever edited in between |
| 8 | One command is one atomic edit: `set` with several ports, or one `insert` of one node, or one `remove` | No edit script or tree syntax to own on a command line |
| 9 | A binding is written as a mission file writes it, `$key`, `~` and `$$` too, read by `binding_from_yaml`. `tree` prints a value with `to_text`, and `set` takes it back. So the CLI links `core_yaml` | One spelling to learn and one reader. Copy from `tree`, paste into `set` |
| 10 | The CLI fits a value to its port's type before it sends it, with `catalog/types` and `catalog/nodes` | The wire has no field names, so the sender must know the type. A mistake is told without a round trip, in `coerce`'s words |
| 11 | **D** `set` changes only the fields of a struct that are named, at any depth of structs, and prints the node as the Core then has it. A list is replaced whole. In a list's items, in a mission file and in an `insert` there is nothing to keep, so there a field left out takes its type's default | `target={north: 70}` on a live vehicle must not turn it to east 0 at the surface |
| 12 | The CLI fills in the other fields from the tree it read, and sends the whole value against that revision. If another edit came in between, it reads and fills in again | The base revision already guards the read, so the wire needs no partial value |
| 13 | On a port bound to a key or not set on the node, `set` refuses a struct written in part | The catalog does not carry a port's default yet (#117), and a guess is what row 11 forbids |
| 14 | A command that changes something says which Core it did it to: `auv1: stopped`. What only reads does not. An error of any command names the Core too, once one is chosen: `poseidon: auv1: refused, busy: ...` | In a terminal where the client of a team was forgotten, a bare `stop` stops the first robot, and only the name shows it |
| 15 | `cores` says on stderr when fewer Cores answer than the client file lists endpoints. It exits 0 while one answers | A robot out of reach must not look like one that is not there. The file has no names, so it is a count. Two Cores behind one endpoint can hide one that is missing |
| 16 | The client stops trying to connect after 10 s by the clock, once the try it is in has ended. A `stop` that fails says whether one was sent, and to stop the robot at its platform if nothing answers. It alone goes on sending for its 30 s when the link is gone: a `start` that arrives that late would surprise. After 2 s without an answer it says that it is not confirmed yet and goes on trying: a timer beside the command, so the wait to connect counts too | It counted 101 tries. A frozen Core still takes a connection, so each try cost Zenoh's 10 s, and a stop was silent for 17 minutes |
| 17 | A control character is printed as `\x1b`, whatever text it is in. A line break and a tab stay. The Core's log does the same | Names, descriptions and values come from other clients, and a terminal obeys such characters. One filter on all that both programs print, so no new line of output can forget it |
| 18 | `watch <key>...` prints what the keys hold in one line beside the events, once a second or by `--every`. `read` prints them once, and `keys` lists them | The CLI knows no vehicle, so the names come from the command line. `?` stands for a key without a value, and one older than a second has its age. Each time it asks once and waits a second at most: the next time is the retry, so a silent Core holds up no event |
| 19 | `track <key>...` writes a flight as CSV, with the columns of a headless track. It begins with the flight that is under way or the next one, and ends with it, by the change events. Without an answer it leaves out the row, says so once on stderr, and goes on | The client keeps the file, so no robot's disk fills. One function makes the columns of both. The state was first asked for once per row and nothing else, which joined two flights and never saw a short one, so the events now say where a flight begins and ends. At first a client was not told the types in the fallback tree, and its rows had none. Now they do (ADR 0012, row 33). The time is the client's, and a behavior shorter than `--every` can be missed. A track made on the robot, with every tick, is #139 |
| 20 | A start takes values as `input=value`, read as row 9 says and fitted by the interface in `tree/get`, which is of the revision that starts. `tree` lists the inputs, and `state` prints what the last start gave | The catalog has the newest revision of a name only |

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 9: the CLI links `core_yaml`, so there is no second reader of literals.
- Row 14: every command that changes something names the Core it acted on, `set`, `insert`, `remove` and `save` too.
