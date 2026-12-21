# ADR 0007: One mission state machine, and failure leads back to the mission

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand

Closes C1. Replaces "nothing follows the fallback tree" and the restart code in `main.cpp`.

```mermaid
stateDiagram-v2
  [*] --> Idle
  Idle --> Mission: start
  Mission --> Idle: succeeds, or stop
  Mission --> Recovery: fails, constraint breach, or a restart found it flying
  Recovery --> Mission: fallback succeeds, constraints hold, tries left
  Recovery --> Idle: fallback fails, tries spent, or stop
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | After the fallback | **D** If it succeeds and every constraint holds, the mission starts again. A bounded number of times, then idle |
| 2 | Restart | **D** The same path: a Core that finds a mission was flying enters Recovery |
| 3 | Owner | One unit in `core_engine` owns the state. The API, `main.cpp` and the engine ask it |
| 4 | "Starts again" | From the root, with new node objects and the same arguments |
| 5 | Progress | A mission marks keys `kept: true`. The Core writes them to the state folder when they change and restores them on a re-run and on a restart. Everything else starts unset |
| 6 | Tries | `recoveries` in the platform file, default 3. A mission that then runs clean for 60 s gets them back |
| 7 | `restart:` setting | `resume` (default, this ADR), `idle` |
| 8 | No fallback tree set | Recovery is empty: idle, as today |
| 9 | Result | Only the last run's result is the mission's result. Each recovery is an event with its cause |

## Multi-agent

- State, cause and tries left go in the summary and the future beacon, so a peer can tell "recovering" from "orphaned".
- A lost operator is not a failure. The mission flies on, and the lease (ADR 0003) decides who may take over.

## Contract changes

Triton: state `RECOVERING`, causes `CONSTRAINT`, `RESTART`, `RESUMED`. YAML: `kept:` on a key.

## Revisit when

- A mission needs to resume mid-tree, not from the root: that needs node state saved, which nothing here does.
