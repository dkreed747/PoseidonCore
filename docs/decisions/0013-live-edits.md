# ADR 0013: A live edit is three ops on a draft, and the compiler is the only validator

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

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
| 3 | The Api keeps a draft per mission, made at its first get, edit or start: subtrees expanded, every node numbered. A start flies the draft | A live edit is an edit that happens to find its mission running |
| 4 | A node ID lives in the draft (`NodeDef::id`), counts up from 1 and is never reused | IDs hold across edits and starts, until the Core restarts |
| 5 | An inserted node that names a saved subtree is expanded on the way in, and the reply's `assigned` lists every node it became | `tree/edit` and the engine did not change |
| 6 | `engine.edit(tree)` keeps a node, object and status, when its ID, type and resolved ports are unchanged and its children are unchanged up to the last one it ever ticked | A composite counts its place in children it has ticked. Behind those, a child can come or go without it knowing |
| 7 | Every other node is new. If it was running, it and all below it are stopped with `StopReason::Edited`, by the engine's own `halt` | One stop path. The parent ticks the child again as a fresh node |
| 8 | The engine reports an `Edited` event after the stops. Events before it use the old tree's indexes, after it the new tree's | The rule `Started` follows. The Api swaps its index-to-ID table on it |
| 9 | On the wire a live edit is `MissionChanged` RUNNING with cause `EDITED`, the new revision and the client. It voids nothing | A watcher knows to call `tree/get`. Kept IDs still mean what they meant |
| 10 | An edit has at most 256 ops. The compiler refuses an ID used twice and a tree over `kMaxNodes` or `kMaxDepth`, and an insert past them is refused on the spot | Every op walks the draft on the tick thread, and edits do not pass the YAML reader's limits |

What it leaves out: #127. Where the keep rule surprises: #128.
