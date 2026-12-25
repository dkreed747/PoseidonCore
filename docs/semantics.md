# Semantics: what the engine promises a node

The rules a plugin writer can rely on, as the code keeps them today. A rule names the test that
holds it, one that fails when the code breaks the rule. The configure refuses a name that is no
GoogleTest test (`cmake/rules.cmake`). It does not check one like
`poseidon_core_flies_in_real_time`, which is a run of the Core that CTest makes. Where a rule is a
choice, `docs/decisions/` has the reason.

## A tick

```mermaid
flowchart LR
  latch["1. Latch telemetry<br/>pushed since the last tick"] --> tree["2. Tick the root"]
  tree --> out["3. Every Io sends<br/>the command keys"] --> events["4. Hand the tick's<br/>events to the sink"]
```

- The steps keep this order.
  `EngineTest.AMissionDrivesThePlatformAndThenNobodyCommandsIt`,
  `Engine.AnIoThatThrowsWhileMakingItselfSafeIsAFaultAndTheNextIoIsStillSafe`
- One thread runs all four steps, applies what a client commands between two ticks, and makes the
  nodes. So a node and an Io's `send` never overlap. A port's check is asked on the API's thread
  too, for a literal, while nodes tick: it must not touch anything they share. No test is needed:
  of the API, only `Api::apply` is given the engine, and the tick thread calls it.
- `push`, on the `Ingest` an Io is made with, is the only call another thread may make. The latest
  sample per key wins.
  `EngineThreads.LatchesTelemetryPushedFromAnotherThread`,
  `Freshness.TheLastOfTwoSamplesInOneTickIsTheOneRead`
- An Io pushes only the telemetry it declares. Any other key, also one that another Io declares, is a
  fault that names the Io and the key, and the value is dropped.
  `EngineTest.AnIoPushesOnlyTheTelemetryItDeclares`
- A node sees one time for the whole tick, `ctx.now()`. Served, it is the steady clock at the
  tick's start. Headless, it is the tick's number times 0.1 s, unless the platform file says
  `real_time`.
  `EngineTest.EveryNodeSeesTheTicksOneTime`,
  `Clock.HeadlessItIsTheTicksNumberTimesATenthOfASecond`, `poseidon_core_flies_in_real_time`
- The served Core ticks ten times a second, and so does a headless one with `real_time`. A tick that
  runs over its period skips the ticks it ran over and raises a fault. The first tick of a served
  Core is part of its start, so it raises none. A tick that never returns ends the process
  (`watchdog_seconds`).
  `HungTest.ReportsATickThatOverrunsAndFliesOn`, `SlowStartTest.IsNoFault`,
  `HungTest.EndsTheCoreWhoseTickHangs`, `Clock.InRealTimeATickThatOverranIsFollowedByTheNextOneDue`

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
| `stop` is called once on a node that last returned Running and will not be ticked again | Otherwise only on a node whose `tick` threw, see below | `EngineTest.ParallelSucceedsOnAsManyChildrenAsItIsToldAndStopsTheRest`, `EngineTest.AThrowFromAStopIsAFaultAndTheStopCounts` |
| A parent that ends, or does not tick a running child this tick, has that child stopped for it | The engine does it, reason `Preempted`. No parent can forget | `EngineTest.ParallelFailsFastAndTheEngineStopsItsRunningChildren`, `EngineTest.SequenceWithoutMemoryRechecksFromTheFirstChild` |
| Children stop before their parent | Depth first. The exception: a parent that throws is stopped first, then its running children | `EngineTest.ChildrenStopBeforeTheirParentUnlessItThrew` |
| A throw from `tick` is a Failure and a fault that names the node | The node is stopped, reason `Completed`, also if it never returned Running. If that throws too, both are faults, the one from `tick` first | `EngineTest.FaultsFailTheNodeNotTheEngine`, `EngineTest.AThrowFromATickIsReportedBeforeTheThrowFromItsStop`, `StandardPlugin.ANodeHearsWhyItIsStopped` |
| A throw from `stop` is a fault. The stop still counts | An `Action` that ends by itself runs `on_stop` inside its tick, so a throw there also turns its Success into a Failure | `EngineTest.AThrowFromAStopIsAFaultAndTheStopCounts`, `StandardPlugin.AStopThatThrewIsNotRepeatedWhileTheTreeFlies` |
| For an `Action`, every `on_start` is followed by exactly one `on_stop` | Also when it returns Success or Failure by itself, reason `Completed` | `Action.StartsTicksAndStopsOnceWhenItCompletes`, `Action.StopsOnceWithTheReasonWhenPreemptedAndRestartsAfter` |
| A `stop` or `on_stop` reads ports and cannot write one | It is given a `ReadContext`, and `set` needs a `TickContext`. So a write there does not compile | `Action.AWriteInOnStopDoesNotCompile` |
| A `Condition` never returns Running | It answers within the tick | None needed: `evaluate` returns a `bool` |
| A node object lives for one run of its tree | A new mission, the fallback tree or a restart makes new objects. The fallback tree's are made before the mission starts, beside the mission's own, so take a device in `on_start` and not in the constructor. Within a run, a node that starts again is the same object, so `on_start` resets its plain members | `EngineTest.ANodeObjectLivesForOneRunOfItsTree`, `StandardPlugin.AMissionThatReplacesItselfStartsWithItsStateAsDeclared`, `EngineTest.AMissionIsRefusedWhileItsFallbackTreeCannotBeMade` |

Stop reasons: `Completed` (it ended by itself), `Preempted` (its parent moved on),
`MissionStopped` (the operator's stop, the time limit, a new mission, shutdown), `Edited` (a live
edit replaced it, or changed its ports). `StandardPlugin.ANodeHearsWhyItIsStopped`,
`EngineTest.StopAndReplaceStopRunningActions`,
`EngineTest.AMissionPastItsTimeLimitIsStoppedAndHasFailed`,
`EngineTest.ALiveEditKeepsTheStateOfEveryNodeItDoesNotTouch`

## Progress

What a node has done lives in the Core, in two forms: how each of its children ended
and its `State<T>` members. So a mission that a restart interrupts can go on where it was, with new
node objects.

| Rule | Detail | Test |
| --- | --- | --- |
| A node starts with its `State` as declared | Each run, also after it was preempted. After an edit of its ports or a resume, the next run has the `State` as it was, also when its parent runs another child first. Declared `Lasts::Mission`, it is never cleared | `EngineTest.EachRunOfANodeStartsWithItsStateAsDeclared`, `ResumeTest.ARestoredChildThatIsPassedOverStartsAfreshInTheNextRunOfItsParent`, `StandardPlugin.AnEditedActionKeepsItsStateWhileItsParentRunsAnotherChildFirst`, `StandardPlugin.OneShotRunsItsChildOnceAndKeepsTheResult` |
| A mission that resumes repeats nothing that had finished | A finished child is not ticked. An unfinished one starts, an action by `on_start`, with the `State` it had. The mission's own keys have their values | `ResumeTest.AFailedMissionGoesOnWithNewNodesAndRepeatsNothingThatHadFinished`, `StandardPlugin.AMissionPastItsTimeLimitResumesWithWhatHadFinishedAndTheTimeItRan` |
| A `Sequence` or `Fallback` with `repeat_on_resume: true` runs its finished children again | For a step such as "sonar on", see below. The interrupted child still goes on from its `State` | `ResumeTest.ASequenceThatRepeatsOnResumeRunsItsFinishedStepsAndKeepsTheInterruptedOne`, `StandardPlugin.AFallbackThatRepeatsOnResumeRunsItsFailedChildrenAgain` |
| A node that gave up has its tries back | `Fallback`, `Retry`, `Timeout`. A child that a `Fallback` had gone past starts afresh, and the last one goes on where it was. A `OneShot` whose child failed has no second try | `ResumeTest.AFallbackThatFailedStartsAllButItsLastChildAfresh`, `StandardPlugin.RetryAndRepeatGoOnCountingWhenTheMissionResumes`, `StandardPlugin.TimeoutHasTheTimeItHadLeftWhenTheMissionResumes`, `StandardPlugin.AOneShotWhoseChildFailedHasNoSecondTryWhenTheMissionResumes` |
| A `Parallel` counts the children that had ended, successes and failures | Interrupted, it runs only the others. One that gave up also runs its failed children again: the last to fail goes on where it was, the others start afresh. Without memory it runs them all, as in any tick | `ResumeTest.AParallelCountsTheChildrenThatHadEndedBeforeTheInterruption`, `ResumeTest.AParallelThatFailedTriesItsFailedChildrenAgainAndKeepsTheRest`, `ResumeTest.AParallelWithoutMemoryAsksAFinishedChildAgain` |
| `Timeout` counts the time its child ran, not the time between | | `StandardPlugin.TimeoutHasTheTimeItHadLeftWhenTheMissionResumes`, `StandardPlugin.AMissionPastItsTimeLimitResumesWithWhatHadFinishedAndTheTimeItRan` |
| A `State` whose first value cannot be saved is refused with its plugin | Such as an enum value that its line leaves out. A later one, or text that is not UTF-8, is a fault when it is saved, the initial value is saved in its place, and the node flies on with its own | `State.IsRefusedWithAnInitialValueThatNoValueCanHold`, `EngineTest.AStateThatNoValueCanHoldIsAFaultWhenItIsSaved`, `EngineTest.TextThatIsNotUtf8IsAFaultWhenItIsSaved` |
| `OneShot` runs its child once a mission, however often that resumes | Interrupted midway, the child runs again | `StandardPlugin.OneShotDoesNotRunItsChildAgainWhenTheMissionResumes`, `StandardPlugin.OneShotRunsItsChildOnceAndKeepsTheResult` |

A finished check, such as "GPS fixed", is not asked again either. Repeat it on resume, or put it in a
`Sequence` without memory, which asks every tick.
`ResumeTest.AFailedMissionGoesOnWithNewNodesAndRepeatsNothingThatHadFinished`

`repeat_on_resume` repeats every finished child of its own node, so give the legs a `Sequence` of
their own. Here a mission is interrupted in its survey, at line 3:

| `Sequence` with `repeat_on_resume: true` over | On resume |
| --- | --- |
| sonar on, `Sequence` [leg 1, leg 2, survey], sonar off | Sonar on, the survey from line 3, sonar off |
| sonar on, leg 1, leg 2, survey, sonar off | Sonar on, **legs 1 and 2 again**, the survey from line 3, sonar off |

A mission resumes after a restart of the Core, from the progress in the `state` folder. That is
looked at each second, and at once when a node has ended if the last change is a second old. So a crash
can take back the last second: a step that ended in it may run again.
`LatestProgressTest.IsLookedAtEachSecondAndWhenANodeHasEnded`,
`LatestProgressTest.ChangesInTheTickInWhichANodeEndsAndNotBefore`,
`SavedProgressTest.ReadsBackWhatItWrote`,
`SavedProgressTest.ReadsBackMoreThanAMissionFileMayHave`

## Composites

These three are all there are. The Core refuses a plugin that adds one:
`LoaderTest.RefusesWhatIsNotAPluginForThisCore`.

| Node | Each tick | `memory` | Test |
| --- | --- | --- | --- |
| `Sequence` | Ticks children in order until one does not succeed | `true` (default): resumes at the running child. `false`: starts from the first child every tick, so an earlier condition is checked again and can preempt | `EngineTest.AMissionDrivesThePlatformAndThenNobodyCommandsIt`, `EngineTest.SequenceWithoutMemoryRechecksFromTheFirstChild` |
| `Fallback` | Ticks children in order until one does not fail | The same | `EngineTest.FallbackWithoutMemoryPreemptsWhenAnEarlierChildSucceeds` |
| `Parallel` | Ticks every child that has not ended. Succeeds when all have succeeded, or as many as `successes` says. Fails as soon as `failures` children have, or too few can still succeed | `true` (default): a child that has ended counts and is not ticked again. `false`: ticks every child in every tick, and counts what they return in this one | `EngineTest.ParallelFailsFastAndTheEngineStopsItsRunningChildren`, `EngineTest.ParallelSucceedsOnAsManyChildrenAsItIsToldAndStopsTheRest`, `EngineTest.AParallelFailsWithAsManyFailuresAsItIsToldAndStopsTheRest`, `EngineTest.AParallelWithoutMemoryAsksEveryChildAgainInEveryTick` |

Without memory, a child that already finished is ticked again from its start.
`EngineTest.ANodeObjectLivesForOneRunOfItsTree`,
`StandardPlugin.RetryAndRepeatCountAfreshAfterBeingPreempted`

So a `Parallel` without memory fails when a check in it no longer holds, and succeeds only in a tick in
which enough children do: two steps that end in different ticks both begin again.
`EngineTest.AParallelWithoutMemoryFailsWhenACheckNoLongerHolds`,
`EngineTest.AParallelWithoutMemorySucceedsInATickInWhichEnoughChildrenDo`

Drive to a waypoint, or until the battery is down to half, whichever comes first:

```yaml
type: Parallel
ports: { successes: 1, failures: 1 }
children:
  - type: LocalMoveToWaypoint
    ports: { target: { north: 500 } }
  - type: Retry
    ports: { times: 100000 }
    children:
      - type: Within
        ports: { value: $engineering.battery, band: { low: 0, high: 0.5 } }
```

What `successes` does to a `Parallel` of three children:

| `successes` | Succeeds with | Fails with |
| --- | --- | --- |
| Left out | The third success | The first failure |
| `2` | The second success | The second failure |
| `1` | The first success | The third failure |
| `4` | Never: the mission or the live edit is refused | From a key, its next tick, with a fault that says so |

- `failures` ends it sooner. Set it to 1 beside `successes: 1` when a child never ends by itself:
  without it a drive that fails leaves the vehicle adrift until the other child fails too.
- `EngineTest.ACountThatAParallelCannotReachIsRefusedAtCompileAndFromAKeyAtTheTick`,
  `ApiTest.RefusesALiveEditThatLeavesAParallelTooFewChildrenAndTheMissionFliesOn`
- The children after the one that decides it are not ticked, and those still running are stopped.
  `EngineTest.AParallelFailsWithAsManyFailuresAsItIsToldAndStopsTheRest`
- A child that fails on a second write to a command key counts as a failure like any other. So two
  children that both drive, under `successes: 1`, fly only the first: that is no race between two
  routes. `EngineTest.FaultsFailTheNodeNotTheEngine`,
  `EngineTest.ANodeThatTookACommandOverKeepsItWhileItRuns`

## Ports and keys

- A node reaches only its own ports. A port is bound to a literal, a mission key, or a world key
  that an Io declares. `EngineTest.CompilerReportsEveryMistake`
- A port reads nothing from a key never written, and from telemetry older than its `max_age_s`. If
  the port needs a value, the node fails, with a fault that names the key and its age unless the key
  is another robot's.
  `EngineTest.StaleTelemetryReadsAsUnsetAndBadSamplesAreFaults`,
  `Freshness.APortThatNeedsAValueNamesTheKeyAndItsAge`
- `$peer.<role>.<key>` is that key of the robot whose mission has the role, the newest if there are
  several, by the age each value had when it was sent and its time on the way. It reads as nothing past
  the max age that `shared` gives the key on the robot that reads, and in the next tick once no robot has the role.
  `PeersTest.APortReadsTheNewestValueOfTheRobotsWithARole`,
  `PeersTest.AValueIsGoodForTheMaxAgeOfItsKeyOnOtherRobotsAndThenReadsAsNothing`,
  `PeersTest.AValueIsGoneWithTheRoleOfItsRobot`
- A shared key that a robot in reach reads, in the mission it flies or in the fallback tree that may follow, is
  sent before the others. Those go in room that is left, and lead in one frame of 16. A robot that has not said yet
  what it reads counts as a reader of every key.
  `TwoThatHearEachOther.*`,
  `PeersTest.TheKeysReadOfPeersAreThoseOfTheMissionAndOfTheFallbackTreeThatMayFollow`
- A port that needs a value and has none of another robot fails its node without a fault: to be out of
  reach is a normal case. A `Fallback` above it goes on with its next child. If the mission fails in
  that same tick, one fault says what was missing.
  `PeersTest.ARobotOutOfReachFailsTheNodeThatNeedsItWithoutAFault`,
  `PeersTest.AMissionThatFailsForWantOfAPeerSaysSoOnce`
- `$team.peers` always has a value: the other robots that this one has known of, by number. A robot that
  falls silent stays in it, with the age of its last word, and that is no fault. It is empty without links.
  `Engine.AMissionReadsTheListOfItsTeamWhichIsEmptyWithoutLinks`,
  `ScoutAndReader.APeerIsListedWithWhatItSaidAndStaysWhenItFallsSilent`,
  `Graph.ARobotThatOnlyOthersHearIsAPeerWithItsPathAndNotItsName`
- While a tree gives the command `team.silent_until`, the robot says one last word on each link and then sends
  nothing to its team. It goes on hearing. That ends at the time the key holds, when the node that gives it is
  stopped, and with the mission: a fallback tree speaks. The others keep it in reach until its time is over,
  and no way leads through it. No link gives a frame before the first tick of the tree after a start, so a
  quiet fallback tree is quiet from the first.
  `Silence.*`, `SilentMiddle.*`, `TeamTest.ASilentRobotGivesItsLinksNothingAndIsNotLost`,
  `ScoutAndReader.TheLastWordComesFirstOnceOnEachLinkAndThenNothing`,
  `TeamTest.NoLinkSpeaksBeforeTheCoreHasSaidWhetherTheRobotIsSilent`
- A peer's `holder` follows a take, a pass and a release with the next frame. It has no name where the two
  authority files are known to differ. `Roster.APeerSaysWhoHoldsControlOfItAsSoonAsThatChanges`,
  `Roster.AHolderHasNoNameWhereTheAuthorityFilesDifferAndBothRobotsSaySo`
- No key or port of an Io, a mission or a subtree has a name that starts with `peer.`.
  `Mission.NoKeyOrPortHasTheNameOfAnotherRobotsKey`, `Registry.RejectsDuplicateAndUnusableIo`
- `port.sample(ctx)` tells the two apart, and gives a value's age and the tick it was written in.
  A command counts as never written once the tree that wrote it has ended. A key that a resumed
  mission gets back counts as written when the mission resumes.
  `Freshness.*`
- A read lends the value until the tick ends. It stays as it was read, even when its key is written
  again in the same tick. A node that wants it in a later tick keeps a copy.
  `Engine.ALentValueStaysAsItIsUntilTheTickEnds`
- To stop the platform, a node stops writing. While a tree flies, the fallback tree too, a command
  that nothing writes is released once it is older than its `max_age_s`. That is so while its node
  runs on, and after the node has ended by itself, by a throw too. An Io and a node then both find
  no value. `EngineTest.ACommandThatAFlyingTreeStopsWritingIsReleasedAfterItsMaxAge`
- A node that is stopped before it has ended leaves no command, whether its parent, a live edit or
  the end of the mission stops it: what it wrote last is released in the stop, unless another node
  has written the key since. A step of a preempted branch that had already ended by itself is not
  stopped, so its command stays for the key's max age.
  `EngineTest.ABranchThatPreemptsLeavesNoCommandOfTheNodeItStops`,
  `EngineTest.ANodeStoppedInTheTickInWhichItCommandedLeavesNoCommand`,
  `EngineTest.ANodeStoppedAsTheMissionEndsLeavesNoCommand`,
  `EngineTest.ANodeThatALiveEditTakesOutLeavesNoCommand`,
  `EngineTest.AStoppedNodeLeavesWhatAnotherHasWrittenSince`
- `Retry` and `Repeat` run their child again in the next tick. If a node below them was stopped, such
  as by a `Timeout`, nobody commands its keys for that one tick, or for longer if what runs next
  writes them later. So a payload under a `Repeat` goes off and on again between two rounds.
  `StandardPlugin.ARetryOfAChildThatTimedOutHasOneTickWithoutItsCommand`
- A stop releases every command at once: the next `send` finds only what a mission started since has
  written. `EngineTest.AStopBetweenTwoTicksReleasesEveryCommandBeforeTheNextSend`
- When a mission fails and a fallback tree follows, every command is released and the fallback tree
  has its first tick, before that tick's `send`. So the vehicle gets nothing more of the failed
  mission, and no tick without a command that the fallback tree gives at once. Its nodes see the
  same `ctx.now()`, and a mission that failed by a throw or a slow tick hands over in the same way.
  `EngineTest.NothingOfAFailedMissionIsSentOnceItHasFailed`,
  `EngineTest.AMissionPastItsTimeLimitHandsOverWithoutATickOfItsCommands`,
  `poseidon_core_hands_over_in_a_tick_that_overran`
- When a tree ends and none follows, what its nodes that ended by themselves wrote in the last tick
  is still sent in that tick. The next `send` finds nothing.
  `EngineTest.WhatATreeCommandsInItsLastTickIsSentOnce`,
  `Freshness.WhatATreeCommandsInTheTickItFailsInIsSentOnce`
- An engine that ends stops its tree and sends once more, so every Io hears that nobody commands.
  `EngineTest.AnEngineThatEndsTellsEveryIoThatNobodyCommands`
- What the platform does with a command that nobody commands is its Io's to decide. An Io that throws
  is a fault, and the others still have their `send`.
  `Engine.AnIoThatThrowsWhileMakingItselfSafeIsAFaultAndTheNextIoIsStillSafe`
- A value that fails the port's check fails the node with a fault. A literal is checked when the
  mission is compiled or edited, before it flies.
  `EngineTest.APortsCheckRefusesALiteralAtCompileAndAKeysValueAtTheTick`
- A node that commands a key has it while it runs, also in the ticks in which it writes nothing. It
  gives the key up when it ends or is stopped, or when the command is older than its `max_age_s`. A
  live edit leaves the key with the node that has it, unless its port is now bound to another.
  `EngineTest.ARunningNodeKeepsItsCommandInTheTicksInWhichItWritesNothing`,
  `EngineTest.ANodeKeepsItsCommandFromTheNodesBelowIt`,
  `EngineTest.ANodeThatEndedHasGivenItsCommandUpInTheNextTick`,
  `EngineTest.ANodeLosesACommandThatIsTooOldToTheNextThatWritesIt`,
  `EngineTest.ANodeThatWritesInEveryTickKeepsItsCommandPastTheMaxAge`,
  `EngineTest.ALiveEditLeavesACommandWithTheNodeThatHasIt`,
  `EngineTest.ALiveEditThatMovesAPortToAnotherKeyGivesTheCommandUp`
- The next step may write the key in the tick in which the one before it ends or is stopped, and the
  Io gets the last value. So two survey legs in a row fly.
  `EngineTest.ACommandPassesToTheNextNodeInTheTickInWhichItsWriterEnds`,
  `EngineTest.ANodeThatTookACommandOverKeepsItWhileItRuns`
- A branch that preempts takes the key from the node it preempts, which is stopped in that tick if
  the branch runs on. So under `memory: false` "battery low, drive home" takes over from the survey.
  If the branch ends and the node runs on, the node has the key as before.
  A node that commands a key instead of ticking its child takes it over in the same way.
  `EngineTest.ANodeThatCommandsInsteadOfTickingItsChildTakesTheCommandOver`,
  `EngineTest.ABranchThatPreemptsTakesTheCommandOver`,
  `EngineTest.ABranchThatEndsLeavesTheCommandWithTheNodeThatRunsOn`,
  `EngineTest.ABranchThatPreemptsUnderAParallelLeavesNothingToASibling`
- Any other write to a key that a node has throws, which fails the node that made it, and the fault
  names both nodes. Two children of a `Parallel` cannot share one setpoint, whichever comes first,
  and also in the tick in which one of them ends. Nor can a node write a key twice in a tick.
  `EngineTest.TwoChildrenOfAParallelClashOverACommandInEitherOrder`,
  `EngineTest.ADecoratorCannotCommandWhatItsRunningChildDoes`,
  `EngineTest.ANodeCommandsAKeyOnceATickHoweverOftenItIsRun`,
  `EngineTest.ARefusedCommandNamesBothNodes`

## A mission's life

```mermaid
flowchart LR
  idle["Idle"] -->|"start"| mission["Mission"]
  mission -->|"root succeeds, or stop"| idle
  mission -->|"root fails, or the time limit,<br/>and it has a fallback tree"| fallback["Fallback tree"]
  mission -->|"the same, and it has none"| idle
  fallback -->|"ends, or stop"| idle
  boot["Core starts on a record<br/>of a mission"] -->|"restart 1 to 3 in a row"| mission
  boot -->|"it cannot go on, or restart 4"| fallback
  again["Core starts on a record<br/>of the fallback tree"] -->|"restart 1 to 3 in a row"| fallback
  boot -->|"restart: idle, last seen flying<br/>over 5 min ago, or nobody knows when,<br/>or it cannot go on or restart 4<br/>and it has no fallback tree,<br/>or none that can be made"| idle
  again -->|"restart: idle, restart 4, last seen<br/>over 5 min ago, or nobody knows when"| idle
```

- A start is refused while a mission runs. The fallback tree never blocks a start.
  `EngineTest.StopAndReplaceStopRunningActions`, `EngineTest.AFailedMissionHandsOverToTheFallbackTree`
- A mission is refused while its fallback tree cannot be made, so a handover never fails.
  `EngineTest.AMissionIsRefusedWhileItsFallbackTreeCannotBeMade`. If what it needs is held by the
  fallback tree that flies now, a stop frees it:
  `EngineTest.TheNodesOfATreeAreGoneOnceTheEngineIsIdle`
- A mission with `fallback: none` has no fallback tree, whatever the platform file names, and none
  is made for it. `EngineTest.NoFallbackFollowsAMissionThatWantsNone`,
  `ApiTest.NoFallbackTreeFollowsAFailedMissionThatWantsNone`,
  `RestartTest.GoesOnWithAMissionThatWantsNoFallbackTreeAndStaysIdleWhereItCannot`
- Nothing follows the fallback tree. Idle means that nobody commands the platform.
  `EngineTest.NoFallbackFollowsASuccessAStopOrAFailedFallback`
- A failure is final. From the fallback tree the Core never goes back to the mission by itself: to go
  on, start a mission. `RestartTest.FliesTheFallbackTreeWhenTheEditsCouldNotBeSaved`. One exception: a
  disk that refused to record the failure, and is healthy again at the next start, has the old record
  of the mission, which then goes on (ADR 0014, row 20a).
- A Core that is told to end forgets the mission, also while it starts.
  `RestartTest.ACoreToldToEndWhileItStartsForgetsTheMission`
- After a restart a mission goes on where it was, with what its start gave its inputs, and as it was
  last edited. It cannot when its edits could not be written, or when its revision or its progress
  cannot be read. Then the fallback tree flies. `RestartTest.GoesOnWithAMissionAsItWasEditedInFlight`,
  `RestartTest.GoesOnWithAMissionThatWasEditedBeforeItsStart`,
  `InterruptedTest.DoesNotFlyTheMissionFromBeforeTheEditsWhenTheyAreGone`, `RestartTest.GoesOnWithTheMissionAtTheLegItWasOn`,
  `RestartTest.FliesTheFallbackTreeWhenTheProgressOnRecordIsDamaged`,
  `SaveTest.FliesTheFallbackTreeWhenTheRevisionThatFlewIsGone`
- Neither goes on if it was last seen flying more than 5 minutes ago, or if the Core cannot tell, as
  after a power cut with a clock that stood still. The Core then stays idle.
  `RestartTest.GoesOnWithAMissionThatLastFlewAShortTimeAgo`,
  `RestartTest.WaitsWithAMissionThatLastFlewLongAgo`,
  `RestartTest.WaitsWithAFallbackTreeThatLastFlewLongAgo`,
  `RestartTest.WaitsWhenTheClockWentBackWhileTheComputerWasOff`,
  `RestartRecordTest.NotesEveryTenSecondsThatTheSameStillFlies`,
  `Sighting.DoesNotTrustAClockThatDidNotRunOnWhileTheComputerWasOff`
- The mission and the fallback tree each have three restarts in a row.
  `RestartTest.StaysIdleWhenTheCoreKeepsRestarting`,
  `ResumeTest.TheFallbackTreeAfterAResumedMissionHasRestartsOfItsOwn`
- A Core that a restart left idle is idle after further restarts too, until a mission starts.
  `RestartTest.StaysIdleWhenTheCoreKeepsRestarting`
- A `state` folder that cannot be written is a fault at the start of the Core, before any mission.
  `UnwritableTest.ACoreThatCannotWriteItsStateFolderSaysSoAtTheStart`
- A disk that hangs in the write of the count of restarts, or refuses it, does not keep the Core idle
  after a restart. It tries for a second at most, and then has all of `watchdog_seconds` to make the
  tree. The fallback tree flies then, as the record may be of a mission that was stopped. A disk that
  hangs when the record is read keeps the Core from starting (ADR 0014, row 17a).
  `RestartTest.FliesTheFallbackTreeWhileTheDiskHangs`,
  `RestartTest.FliesTheFallbackTreeAtEachRestartWhileTheDiskRefusesTheCount`,
  `poseidon_core_makes_a_slow_fallback_tree_on_a_hung_disk`
- After a restart the tree that flies first waits for the telemetry that its required inputs read, 10 s
  at most. Then it starts without, and a fault names what is missing. A stop ends the wait.
  `EngineTest.NamesTheTelemetryATreeRequiresThatHasNoValue`,
  `LateTest.TheFallbackTreeWaitsForTheTelemetryItReadsAndForNoOther`,
  `ResumeTest.WaitsForTheTelemetryItNeedsTenSecondsAtMost`,
  `ResumeTest.TelemetryThatArrivesDuringATickEndsTheWaitAtTheNext`,
  `LateForTwoTest.NamesAllTheTelemetryThatIsMissing`,
  `LateTest.TheFallbackTreeFliesWithoutTelemetryAtTheEndOfTheWait`,
  `LateTest.AStopEndsTheWaitForTelemetry`
- A stop is taken from any client, always.
  `AuthorityTest.OneStationCommandsAndAnyoneStops`
- Who may act alone does so only once nobody has been in control for `alone_after_seconds`, and a stop
  starts that wait again. `RightsTest.ActsAloneOnlyOnceNobodyIsInControlAndAStopHoldsItOff`
- A mission flies on when its operator goes silent, and when another takes control.
  `LeaseTest.ASuccessorTakesOverFromAStationThatWentSilentAndTheMissionFliesOn`
- The time limit and a restart are held by `EngineTest.AMissionPastItsTimeLimitIsStoppedAndHasFailed`,
  `RestartTest.GoesOnWithTheMissionAtTheLegItWasOn` and
  `RestartTest.StaysIdleWhenTheCoreKeepsRestarting`. The other
  ways to idle after a restart are held by `IdleRestartTest.WaitsForACommandAfterARestartWhenToldTo`,
  `poseidon_core_stays_idle_when_bare` and `poseidon_core_stays_idle_when_unready`.

## A live edit

- A node whose path and type are still in the tree goes on, with its `State`, how it ended and its
  running children. `EngineTest.ALiveEditKeepsTheStateOfEveryNodeItDoesNotTouch`,
  `StandardPlugin.ALiveEditThatMovesAndChangesAFinishedActionIsForItsNextRun`
- A decorator or composite reads a changed port in its next tick, and nothing under it stops.
  `StandardPlugin.ALiveEditOfADecoratorsSettingLeavesItsChildRunning`,
  `StandardPlugin.ADecoratorOrCompositeReadsAPortThatALiveEditChangedInItsNextTick`
- A running action whose port changed is stopped with `Edited` and starts again with the `State` it
  had. One that has finished stays finished: the value is for its next run.
  `EngineTest.ALiveEditKeepsWhatHasFinishedAndTheStateOfAnActionItStartsAgain`,
  `StandardPlugin.ALiveEditThatMovesAndChangesAFinishedActionIsForItsNextRun`
- A child can come or go anywhere. One added before the running child is next. One removed is
  stopped with `Edited`, with all below it.
  `EngineTest.AChildAddedBehindTheRunningOneLeavesItsParentWhereItIs`,
  `StandardPlugin.ALiveEditInALaterRunOfARepeatedSequenceKeepsItsPlace`,
  `StandardPlugin.ANodeHearsWhyItIsStopped`

## Not promised

| Not promised | Today |
| --- | --- |
| A bound on how long one node may run | The watchdog bounds the whole tick |
| That samples pushed together are latched together | Each key is latched alone |
| That a fault tells of a step that writes and ends before a running node in one tick | Under `memory: false` the step's command is sent until the node writes again, for the step could have run on. Seen only with a behavior that writes now and then |
| That a node above another is refused at once when it takes the key and ticks its child all the same | The child is refused at its next write |
| That a node is destroyed when its run ends | It is kept until its tree has ended. Release things in `on_stop` |
| That edits last over a restart if their mission did not fly | They are in memory only. Save the mission to keep them |
| The time limit across a restart | A mission that goes on has all of `max_seconds` again |
