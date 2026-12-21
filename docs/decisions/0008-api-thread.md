# ADR 0008: An API thread, and the tick stays the engine's only writer

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand

Replaces "requests are answered on the tick thread".

```mermaid
flowchart LR
  zenoh["Zenoh"] --> api["API thread<br/>parse, check authority,<br/>compile, hash, disk"]
  api -->|"commands, FIFO, never dropped"| tick["Tick thread<br/>the only writer of the engine"]
  tick -->|"snapshot, swapped each tick"| api
  io["Io threads"] -->|"telemetry, latest wins"| tick
  team["Team components, later"] -.->|"same two mailboxes"| tick
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Who does the API's work | **D** A second thread. The tick applies ready-made commands at a tick boundary |
| 2 | Reads | Answered from an immutable snapshot the tick publishes. Never wait for a tick |
| 3 | Commands | A bounded FIFO. Full: `BUSY`, never a drop. Stop goes ahead of the queue |
| 4 | What crosses | Compiled trees and plain values. No locks inside the engine |
| 5 | Authority and the reply cache | Live on the API thread |
| 6 | Watchdog | Unchanged. It also watches the API thread's beat |
| 7 | Headless | No API thread. `Engine::tick(now)` stays repeatable |

## Multi-agent

Beacons, replicas and peer requests are network work with the same shape. They join through the two mailboxes (R10), not the tick.

## Contract changes

None on the wire. `BUSY` is a new result code only if the queue is ever full.

## Revisit when

- A plugin crash must not take the API down: a separate process, with ADR 0001.
