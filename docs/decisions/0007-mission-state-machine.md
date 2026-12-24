# ADR 0007: One mission state machine, a failure is final, and a restart goes on

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand. Rows 4 and 5 replaced Dec 21 (#158), rows 1, 2 and 6 Dec 23 (#35)

Until Dec 23, 2026 this page led from a failure back to the mission: the fallback tree, and then the same
mission again, three times. What it said then is at the end.

Closes C1. Replaces "nothing follows the fallback tree" and the restart code in `main.cpp`.

```mermaid
stateDiagram-v2
  [*] --> Idle
  Idle --> Mission: start
  Mission --> Idle: succeeds, or stop
  Mission --> Recovery: fails
  Mission --> Mission: a restart found it flying
  Mission --> Recovery: a restart found it, and it cannot go on
  Recovery --> Recovery: a restart found it flying
  Recovery --> Idle: ends, stop, or too many restarts
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | After the fallback | **D** Dec 23: idle. A failure is final, and the Core never goes from the fallback tree back to a mission by itself. What an author can foresee goes in the tree, such as a leg that is tried another way |
| 2 | Restart | **D** Dec 23: a Core that finds a mission was flying goes on with it, at the leg it was on. The fallback tree flies only where going on cannot work, or after three restarts in a row. One that finds the fallback tree was flying flies that again. **D** Dec 24: neither flies if it was last seen flying over 5 minutes ago, or nobody knows when (ADR 0014, row 20c) |
| 3 | Owner | One unit in `core_engine` owns the state. The API, `main.cpp` and the engine ask it |
| 4 | "Starts again" | **D** Where it was: a finished leg stays finished and the interrupted one starts afresh. New node objects, the same arguments |
| 5 | Progress | **D** The Core owns it: how each child ended, each node's `State<T>` members, and every key of the mission. All of it is saved, with nothing to mark |
| 5a | What a node keeps | Only its `State<T>`. An action that declares one goes on from it, by way of `on_start`. A plain member, such as a device handle, is made anew with the node |
| 5b | Steps to repeat | `repeat_on_resume: true` on a `Sequence` or a `Fallback` runs its finished children again, then the interrupted one from its `State` |
| 5c | A node that gave up | It gets its tries back: a `Fallback` tries all its children again, a `Retry` has all its runs, a `Timeout` all its time. Otherwise the mission would fail again at once |
| 6 | Restarts in a row | The mission has three, and the fallback tree three of its own. Then the Core stays idle (ADR 0014, row 20). The tree that flies is on the record, so that a failure stays final over a restart |
| 7 | `restart:` setting | `resume` (default, this ADR), `idle` |
| 8 | No fallback tree set | Recovery is empty: idle, as today |
| 9 | Result | The mission has one result. That it went on after a restart is an event, with the cause `RESTART` |

## Multi-agent

- State, cause and tries left go in the summary and the future beacon, so a peer can tell "recovering" from "orphaned".
- A lost operator is not a failure. The mission flies on, and the lease (ADR 0003) decides who may take over.

## Contract changes

Triton: cause `RESTART`. Forge ABI 11: `State<T>`, and `child_result`, which left Forge with ABI 16 (ADR 0009, row 1a). YAML: none.

## Built

- The engine is the one owner (row 3): `Engine::mission()` says the phase, the mission's name and its
  restarts, and a `PhaseChanged` event says each change with its cause. The API, the restart record and
  the headless flight keep no state of their own.
- `Engine::progress()` reads the progress out, and `Engine::resume(tree, from, restarts)` flies on from it.
- What is on disk, and when it is written: ADR 0014, rows 16 to 16b.

## What was tried and replaced

| Until Dec 23, 2026 | Why it went |
| --- | --- |
| **D** Dec 16: if the fallback tree succeeds, the mission starts again, a bounded number of times. `recoveries` in the platform file, default 3, given back after 60 s without a fault, and a state `RECOVERING` | It was a second plan beside the tree, and nobody could say what had to be better before a try could help: a low battery would have flown all three. A mission can say in its tree what it tries again |
| **D** Dec 16: a restart takes the same path, the fallback tree first and then the mission | The vehicle would turn for home and back again for a crash that harmed nothing |
| As built from Dec 21: a restart flies the fallback tree, and the mission is over | The progress was not on disk yet |
| To heal a failed mission by a start that goes on from its progress | It is a new mission made from the old one (#456) |

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 5b: steps to run again are marked by `repeat_on_resume: true` on the `Sequence` or `Fallback` around them, and the default goes past them.
- Row 5c: a `Fallback`, `Retry` or `Timeout` that gave up has all its tries or time again.

These are new, each one **D**:

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | A `OneShot` whose child failed, and so failed the mission | Fails again at once each time the mission resumes: once means never twice, for a payload that may have dropped. A `Fallback` around it goes on without it | A failed child runs again when the mission resumes |
| S2 | A child that a `Fallback` gave up on | Starts afresh when the mission resumes. Only the last one, on which the `Fallback` failed, goes on where it was | All go on where they were |
