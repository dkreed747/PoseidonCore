# ADR 0007: One mission state machine, and failure leads back to the mission

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand. Rows 4 and 5 replaced Dec 21 (#158)

The Core has no constraints of its own any more (ADR 0006, Dec 23). What must hold before a mission
starts again, where this page says that they do, is open: #35.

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
| 4 | "Starts again" | **D** Where it was: a finished leg stays finished and the interrupted one starts afresh. New node objects, the same arguments |
| 5 | Progress | **D** The Core owns it: how each child ended, each node's `State<T>` members, and every key of the mission. All of it is saved, with nothing to mark |
| 5a | What a node keeps | Only its `State<T>`. An action that declares one goes on from it, by way of `on_start`. A plain member, such as a device handle, is made anew with the node |
| 5b | Steps to repeat | `repeat_on_resume: true` on a `Sequence` or a `Fallback` runs its finished children again, then the interrupted one from its `State` |
| 5c | A node that gave up | It gets its tries back: a `Fallback` tries all its children again, a `Retry` has all its runs, a `Timeout` all its time. Otherwise the mission would fail again at once |
| 6 | Tries | `recoveries` in the platform file, default 3. A mission that then runs clean for 60 s gets them back |
| 7 | `restart:` setting | `resume` (default, this ADR), `idle` |
| 8 | No fallback tree set | Recovery is empty: idle, as today |
| 9 | Result | Only the last run's result is the mission's result. Each recovery is an event with its cause |

## Multi-agent

- State, cause and tries left go in the summary and the future beacon, so a peer can tell "recovering" from "orphaned".
- A lost operator is not a failure. The mission flies on, and the lease (ADR 0003) decides who may take over.

## Contract changes

Triton: state `RECOVERING`, causes `CONSTRAINT`, `RESTART`, `RESUMED`. Forge ABI 11: `State<T>`, and `child_result`, which left Forge with ABI 16 (ADR 0009, row 1a). YAML: none.

## Built so far

- `Engine::progress()` reads the progress out and `Engine::resume(tree, from, restarts)` puts it back.
- The engine is the one owner (row 3): `Engine::mission()` says the phase, the mission's name and its
  restarts, and a `PhaseChanged` event says each change with its cause. The API, the restart record and
  the headless flight keep no state of their own.
- Recovery is the fallback tree. It ends in idle. Going back to the mission, and writing its progress
  to disk, are the second PR of #35.

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 5b: steps to run again are marked by `repeat_on_resume: true` on the `Sequence` or `Fallback` around them, and the default goes past them.
- Row 5c: a `Fallback`, `Retry` or `Timeout` that gave up has all its tries or time again.

These are new, each one **D**:

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | A `OneShot` whose child failed, and so failed the mission | Fails again at once each time the mission resumes: once means never twice, for a payload that may have dropped. A `Fallback` around it goes on without it | A failed child runs again when the mission resumes |
| S2 | A child that a `Fallback` gave up on | Starts afresh when the mission resumes. Only the last one, on which the `Fallback` failed, goes on where it was | All go on where they were |
