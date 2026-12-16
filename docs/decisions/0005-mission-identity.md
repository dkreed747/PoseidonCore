# ADR 0005: A mission is a hash, a typed signature and a path per node

Dec 15, 2026 · @Devon Reed · status: proposed, calls marked **D** made by Devon on decision cards, the rest are defaults open to veto

Closes R7, R8 and R14. Replaces "files put in the folder by hand" and the in-memory revision counter.

```mermaid
flowchart LR
  draft["Draft<br/>edited over the API"] -->|"save: expand, compile, hash"| rev["Revision<br/>patrol@3fa9c2"]
  rev --> store["Library<br/>folder or database"]
  rev -->|"start(hash, arguments)"| run["Running mission"]
  run -->|"live edit"| unsaved["New revision, recorded<br/>in the state folder"]
  run -->|"ends"| result["expected&lt;outputs, error&gt;"]
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Revision | **D** The hash of the tree's canonical form with every subtree pinned by its own hash |
| 2 | When it is checked | **D** At save: expanded and compiled against the catalog. A start names a hash and cannot return a validation error underway |
| 3 | Parameters | **D** A mission has an interface like a subtree. A start carries typed arguments, checked before flight. It ends with typed outputs or a typed error |
| 4 | What people see | `name@shorthash`. The library keeps the list of hashes per name, newest first. A start by bare name means the newest |
| 5 | Mission or subtree | One thing. `kind:` goes. Anything with an interface can be started or used as a node |
| 6 | Node address | The path of call-site node IDs, `n4/n2/n7`. IDs are stored in the file and survive edits (R8) |
| 7 | Catalog drift | A revision records the hash of the type table and node manifests it compiled against. A Core with a different catalog compiles again before it accepts a start, and refuses at the start, not underway |
| 8 | Live edit | Makes a new revision, unsaved, written to the state folder. So a restart can resume what was flying, and `save` can keep it |
| 9 | Store | An interface of four calls: put, get by hash, list names, history of a name. A folder first. A database is another implementation |
| 10 | Delete | Removes a name. A revision something pins stays |

## Multi-agent

- "Does the peer hold this mission?" is one hash comparison (ADR 0002 takeover gap 3). If not, upload it, and the peer's save checks it against its own catalog.
- Tasking a peer is `start(hash, arguments)` under its authority, the same call an operator makes (ADR 0002 Q8, Q9).

## Contract changes

Triton: `library/save`, `library/get`, hash in place of library ID and revision, start arguments, result in `MissionChanged`. YAML: `id:` on nodes, pinned subtree hashes in the saved form, outputs in `interface`.

## Revisit when

- Hand-written files with no IDs or pins become a burden: today the Core assigns both at save.
