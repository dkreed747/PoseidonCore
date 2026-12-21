# Semantics: what the engine promises a node

The rules a plugin writer can rely on, as the code keeps them today. A rule names the test that
holds it, and the configure refuses a name that is no test (`cmake/rules.cmake`). Where a rule is
a choice, `docs/decisions/` has the reason.

## A tick

```mermaid
flowchart LR
  latch["1. Latch telemetry<br/>pushed since the last tick"] --> tree["2. Tick the root"]
  tree --> out["3. Every Io sends<br/>the command keys"] --> events["4. Hand the tick's<br/>events to the sink"]
```

- One thread runs all four steps. A node, an Io's `send` and the API's requests never overlap.
- `Engine::push` is the only call another thread may make. The latest sample per key wins.
  `EngineThreads.LatchesTelemetryPushedFromAnotherThread`
- A node sees one time for the whole tick, `ctx.now()`. Served, it is the steady clock at the
  tick's start. Headless, it is the tick's number times 0.1 s.
  `EngineTest.EveryNodeSeesTheTicksOneTime`
- The served Core ticks ten times a second. A tick that runs over its period skips the ticks it
  ran over and raises a fault. A tick that never returns ends the process (`watchdog_seconds`).
  `HungTest.ReportsATickThatOverrunsAndFliesOn`, `HungTest.EndsTheCoreWhoseTickHangs`

## A node's life

```mermaid
stateDiagram-v2
  [*] --> Idle
  Idle --> Running: tick returns Running
  Idle --> Idle: tick returns Success or Failure
  Running --> Running: ticked again
  Running --> Idle: returns Success or Failure
  Running --> Idle: stop(why)
```

| Rule | Detail | Test |
| --- | --- | --- |
| `stop` is called once on a node that last returned Running and will not be ticked again | Otherwise only on a node whose `tick` threw, see below | `EngineTest.MissionDrivesThePlatformThenCommandsDecayToTheFailsafe` |
| A parent that ends, or does not tick a running child this tick, has that child stopped for it | The engine does it, reason `Preempted`. A decorator or composite cannot forget | `EngineTest.ParallelFailsFastAndTheEngineStopsItsRunningChildren` |
| Children stop before their parent | Depth first. The exception: a parent that throws is stopped first, then its running children | `EngineTest.ChildrenStopBeforeTheirParentUnlessItThrew` |
| A throw from `tick` is a Failure and a fault that names the node | The node is stopped, reason `Completed`, also if it never returned Running | `EngineTest.FaultsFailTheNodeNotTheEngine` |
| A throw from `stop` is a fault. The stop still counts | An `Action` that ends by itself runs `on_stop` inside its tick, so a throw there also turns its Success into a Failure | `EngineTest.AThrowFromAStopIsAFaultAndTheStopCounts` |
| For an `Action`, every `on_start` is followed by exactly one `on_stop` | Also when it returns Success or Failure by itself, reason `Completed` | `EngineTest.MissionDrivesThePlatformThenCommandsDecayToTheFailsafe` |
| A `Condition` never returns Running | It answers within the tick | None needed: `evaluate` returns a `bool` |
| A node object lives for one run of its tree | A new mission, the fallback tree or a restart makes new objects. Within a run, a node that starts again is the same object, so `on_start` resets its members | `EngineTest.ANodeObjectLivesForOneRunOfItsTree` |

Stop reasons: `Completed` (it ended by itself), `Preempted` (its parent moved on),
`MissionStopped` (the operator's stop, the time limit, a new mission, shutdown), `Edited` (a live
edit replaced it).

## Composites

| Node | Each tick | `memory` | Test |
| --- | --- | --- | --- |
| `Sequence` | Ticks children in order until one does not succeed | `true` (default): resumes at the running child. `false`: starts from the first child every tick, so an earlier condition is checked again and can preempt | `EngineTest.SequenceWithoutMemoryRechecksFromTheFirstChild` |
| `Fallback` | Ticks children in order until one does not fail | The same | `EngineTest.FallbackWithoutMemoryPreemptsWhenAnEarlierChildSucceeds` |
| `Parallel` | Ticks every child that has not succeeded. Fails when one fails, succeeds when all have | None | `EngineTest.ParallelFailsFastAndTheEngineStopsItsRunningChildren` |

Without memory, a child that already finished is ticked again from its start.

## Ports and keys

- A node reaches only its own ports. A port is bound to a literal, a mission key, or a world key
  that an Io declares. `EngineTest.CompilerReportsEveryMistake`
- `ctx.input` returns null for a key never written, and for telemetry older than its `max_age_s`.
  `EngineTest.StaleTelemetryReadsAsUnsetAndBadSamplesAreFaults`
- A read lends the value until the tick ends. It stays as it was read, even when its key is written
  again in the same tick. A node that wants it in a later tick keeps a copy.
  `Engine.ALentValueStaysAsItIsUntilTheTickEnds`
- A command key older than its `max_age_s` reads as its failsafe. So when nothing writes a
  setpoint any more, the platform gets the failsafe.
  `EngineTest.MissionDrivesThePlatformThenCommandsDecayToTheFailsafe`
- A value that fails the port's check fails the node with a fault. A literal is checked when the
  mission is compiled or edited, before it flies.
  `EngineTest.APortsCheckRefusesALiteralAtCompileAndAKeysValueAtTheTick`
- A command key takes one write a tick. A second write throws, which fails the node that made it:
  two children of a `Parallel` cannot both write one setpoint.
  `EngineTest.FaultsFailTheNodeNotTheEngine`
- So `on_stop` must not write command keys. The engine does not refuse it, and the second of two
  writes in a tick fails. After a write by the node itself or by the one that preempts it, that is
  the write in `on_stop`: a brake there is lost. Otherwise it goes through, and a node that takes
  over and writes in the same tick fails. To stop the platform, write nothing: the key decays to
  its failsafe. `EngineTest.ACommandWrittenInOnStopFailsWhicheverNodeWritesSecond`

## A mission's life

```mermaid
flowchart LR
  idle["Idle"] -->|"start"| mission["Mission"]
  mission -->|"root succeeds, or stop"| idle
  mission -->|"root fails, or the time limit,<br/>and a fallback tree is set"| fallback["Fallback tree"]
  mission -->|"the same, and none is set"| idle
  fallback -->|"ends, or stop"| idle
  boot["Core starts on a record"] -->|"restart: fallback"| fallback
  boot -->|"restart: idle, or<br/>restart 4 in a row"| idle
```

- A start is refused while a mission runs. The fallback tree never blocks a start.
  `EngineTest.StopAndReplaceStopRunningActions`, `EngineTest.AFailedMissionHandsOverToTheFallbackTree`
- Nothing follows the fallback tree. Idle means the command keys decay to their failsafes.
  `EngineTest.NoFallbackFollowsASuccessAStopOrAFailedFallback`
- A stop is taken from any client, always.
  `ApiTest.HandsControlToASecondStationWhichThenCommandsAloneButAnyoneStops`
- The time limit and a restart are held by `EngineTest.AMissionPastItsTimeLimitIsStoppedAndHasFailed`,
  `RestartTest.FliesTheFallbackTreeAfterARestartInterruptsAMission` and
  `RestartTest.StaysIdleWhenTheCoreKeepsRestarting`.

## A live edit

A node keeps its object and state when its ID, type and port bindings are unchanged and the
children it has already ticked are the same, in the same order. Every other node is new. If it was
running, it and all below it are stopped with `Edited`.
`EngineTest.ALiveEditKeepsTheStateOfEveryNodeItDoesNotTouch`,
`EngineTest.AChildAddedBehindTheRunningOneLeavesItsParentWhereItIs`

## Not promised

| Not promised | Today |
| --- | --- |
| A bound on how long one node may run | The watchdog bounds the whole tick |
| That samples pushed together are latched together | Each key is latched alone |
| That a node is destroyed when its run ends | It is kept until the next tree starts. Release things in `on_stop` |
| State across a restart | The Core knows only that a mission was interrupted |
