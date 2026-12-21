# ADR 0015: The CLI is a table of commands over a client library

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

| # | Decision | Why |
| --- | --- | --- |
| 1 | `libs/triton_zenoh` is the client half only: discovery, the request header, timeouts, retries. The CLI and `api_tests` are built on it. `Client` takes the station's ID and touches no disk | The test's client code moved, it was not copied |
| 2 | A command is a function and one row of `kCommands` in `main.cpp` | Adding an operation is two small additions. No parser library |
| 3 | Every command first asks `poseidon/*/v1/catalog/identity`, then uses literal keys under the prefix of the Core it found | The only wildcard is on a read. `--core` is needed only when several Cores answer |
| 4 | Discovery returns at the first answer and gives up after 5 s | A lone Core answers in a tick. A query to a Core that has not declared its keys returns at once with nothing, so discovery polls |
| 5 | `start --watch` subscribes, then starts, and follows the events to the mission's end. Exit 0 only for a success | No event is missed, and a script can wait on a mission |
| 6 | A station is a file with one UUID, written at the first run: `$POSEIDON_STATION`, else `~/.config/poseidon/station`. In compose the files live in a named volume and `STATION=b` picks another | Control outlives a run. A file that cannot be written leaves a new ID and a warning, because a stop must never wait on a file |
| 7 | An edit command reads the mission, then edits against that revision. Stale: it reads again, three times at most | Node IDs survive edits, so `remove demo 7` means the same node whoever edited in between |
| 8 | One command is one atomic edit: `set` with several ports, or one `insert` of one node, or one `remove` | No edit script or tree syntax to own on a command line |
| 9 | A binding is written as a mission file writes it, `$key`, `~` and `$$` too, read by `binding_from_yaml`. `tree` prints a value with `to_text`, and `set` takes it back. So the CLI links `core_yaml` | One spelling to learn and one reader. Copy from `tree`, paste into `set` |
| 10 | The CLI fits a value to its port's type before it sends it, with `catalog/types` and `catalog/nodes` | The wire has no field names, so the sender must know the type. A mistake is told without a round trip, in `coerce`'s words |
