# ADR 0008: An API thread, and the tick stays the engine's only writer

Dec 15, 2026 · @Devon Reed · status: built, accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand

Replaces "requests are answered on the tick thread".

```mermaid
flowchart LR
  zenoh["Zenoh's threads<br/>check the size, note who asks"] -->|"requests, or BUSY"| api["API thread<br/>parse, check authority,<br/>compile, hash"]
  zenoh -->|"a stop, ahead of everything"| tick["Tick thread<br/>the only writer of the engine"]
  api -->|"one order at a time"| tick
  tick -->|"the order's outcome, and the snapshot"| api
  io["Io threads"] -->|"telemetry, latest wins"| tick
  team["Team components, later"] -.->|"same two mailboxes"| tick
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Who does the API's work | **D** A second thread. The tick applies ready-made commands at a tick boundary |
| 2 | Reads | Answered from an immutable snapshot, swapped when a tick changed it. Never wait for a tick, but for a Core's first (ADR 0014, row 18) |
| 3 | Commands | One with the tick at a time, the next waits behind it. 16 requests of an operation and 8 MiB of all may wait, then `BUSY`, never a drop |
| 4 | What crosses | Compiled trees and plain values. No locks inside the engine |
| 5 | Authority and the reply cache | Live on the API thread |
| 6 | Watchdog | Watches both threads. The API thread has five times `watchdog_seconds`: when it was set, that thread wrote to the disk, and a slow disk must not end a flight that can still be stopped. Now it waits for the disk 1 s at most (ADR 0014, row 17a). Whether it still needs the five times: #420 |
| 7 | Headless | No API thread. `Engine::tick(now)` stays repeatable |
| 8 | Stop | From Zenoh's thread straight to the tick. It works while the API thread compiles, writes or hangs. A start that arrived before it and has not begun is refused, `STOPPED`: whoever stops the vehicle does not see it start again. `catalog/identity`, which every client asks first, is answered on Zenoh's thread too. The API thread answers the stop, so one can work and get no answer. What Zenoh's threads answer, a refusal or the identity, holds one that receives and one that sends if its client has stopped reading, until that link closes. So there are 16 of each, not 2 and 1. Behind 16 such clients at once a stop still waits, and beside a dozen the identity was seen to take a second, rarely |
| 9 | When a command is answered | After the tick that took it, so what the client reads next is at least as new. A tick that hangs therefore answers nobody |
| 10 | Where a plugin's code runs | A port's check also on the API thread, for a literal, at compile. Everything else of a node on the tick thread, its constructor too |

## Multi-agent

Beacons, replicas and peer requests are network work with the same shape. They join through the two mailboxes (R10), not the tick.

## Contract changes

`BUSY` also means that too many requests wait, and `RESULT_CODE_STOPPED` is new. A client asks again after the first and not after the second.

## Revisit when

- A plugin crash must not take the API down: a separate process, with ADR 0001.

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 6: the API thread has five times `watchdog_seconds`.
