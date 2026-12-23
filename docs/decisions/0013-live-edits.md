# ADR 0013: A live edit is three ops on a draft, and the compiler is the only validator

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his. Rows 6 and 7 replaced Dec 21 (#128)

```mermaid
flowchart LR
  a["Sequence 1<br/>leg 2 ▶ · leg 3"] -->|"set 3 target"| b["Sequence 1<br/>leg 2 ▶ · leg 3′"]
  b -->|"insert under 1, last: leg"| c["Sequence 1<br/>leg 2 ▶ · leg 3′ · leg 4"]
  c -->|"remove 3"| d["Sequence 1<br/>leg 2 ▶ · leg 4"]
```

Leg 2 runs the whole time and is never stopped.

| # | Decision | Why |
| --- | --- | --- |
| 1 | Three ops: `set` a port, `insert` a node with all below it, `remove` a node with all below it. A request is a list of them, applied all or none | Replace is remove plus insert in one request. A parameter change is one `set` |
| 2 | Ops run on a copy, and only a result that compiles is kept | No second rule book. A request may pass through a state that does not compile |
| 3 | The Api keeps a draft per mission, made at its first get, edit or start: the tree as its file has it, and the same expanded. Ops change the first, and a start flies the second | A live edit is an edit that happens to find its mission running |
| 4 | A node keeps the ID of its file (ADR 0005, row 25). A new one gets the next number, and none is used again while the edits last. What a restart finds (ADR 0005, row 29) has the IDs of its nodes, not those of nodes that were removed | IDs hold across edits, starts and restarts |
| 5 | An op names nodes of the mission only. A node inside a subtree is changed through the node that uses it: `set` there runs the subtree with the new values | The mission says `LoiterFor@4c48`, and what flies must be that. Another content is another revision: save it, and use that |
| 6 | `engine.edit(tree)` keeps every node whose path and type are in both trees: object, `State`, result, running children. Only a node that was not there is made | The Core holds how each child ended (`ctx.child_result`), so no composite counts its place and a child can come or go anywhere. No op moves a node to another parent (#127) |
| 6a | A decorator or composite whose ports change runs on and reads the new values in its next tick. A running action is stopped with `Edited` and starts again, with the `State` it had | An action may have read its ports in `on_start`. Clearing its `State` would throw away 57 surveyed lines for a change of speed |
| 6b | `set` on a node that has finished changes what its next run does, and the reply is still `live`. It is not run again | The leg is flown. To fly it again, insert one |
| 6c | A child inserted before the running one is next, and the running one is preempted, which clears its `State` | The order of a `Sequence` is the tree's |
| 7 | A node that is gone, and all below it, is stopped with `StopReason::Edited`, by the engine's own `halt` | One stop path |
| 8 | The engine reports an `Edited` event after the stops. Events before it use the old tree's indexes, after it the new tree's | The rule `PhaseChanged` follows. The Api swaps its index-to-path table on it |
| 9 | On the wire a live edit is `MissionChanged` RUNNING with cause `EDITED`, the new revision and the client. It voids nothing | A watcher knows to call `tree/get`. Kept IDs still mean what they meant |
| 10 | An edit has at most 256 ops. What its inserts add, subtrees written out, has the limits of a mission: `kMaxNodes`, `kMaxDepth` and `kMaxSize`, also if a later op removes it. The mission has them after the last op. The compiler refuses an ID used twice | A small insert can name a large subtree, every op walks the draft while other requests wait, and edits do not pass the YAML reader's limits |

What it leaves out: #127.

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 6a: a running action keeps its `State` when an edit changes its ports, so a survey goes on at its line. The author checks that the line still exists.
