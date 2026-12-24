# ADR 0009: One node contract, one Io contract, and a tick the caller drives

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

What the engine promises a node is `docs/semantics.md`. This is why.

## Forge

| # | Decision | Why |
| --- | --- | --- |
| 1 | One `Node` contract, `tick` and `stop`. A node derives from `Action`, `Condition` or `Decorator`, and a decorator calls `ctx.tick_child()` | The engine ticks one thing, and the base says how many children |
| 1a | **D** Only the Core has composites: `Sequence`, `Fallback` and `Parallel`, each with and without memory. Forge has no `Composite`, and the loader refuses a plugin that registers one by hand. Dec 23, revises "composites need no private API" | We tried composites from plugins for eight days, and no plugin had one. They cost a weaker rule for two behaviors that steer at once, and a mission tree whose meaning depends on the plugins that are loaded. A subtree or a decorator does what one was for |
| 1b | What only a composite needs, the number of children, how each ended and the reset of that, is `CompositeContext` in `core_engine`. A decorator that must know that its child has ended keeps a `State`, as `OneShot` does | An index that is always 0 and a count that is always 1 are parts with no job |
| 2 | The engine, not the parent, stops a running child that was not ticked again | A decorator or composite cannot forget to |
| 3 | A node's settings, such as Sequence `memory`, are input ports | One mechanism for literals, keys and the catalog |
| 4 | A node reaches a world key through a port whose default is a `$key` | The default is the requirement and the access path, and a tree can rebind it, say to a peer's position |
| 5 | One `Io` contract for input, output or both | The simulator and a bridge are both. An input ignores `send` |
| 6 | A key has one `max_age_s` on its own robot: an older value reads as unset. A shared key has a second one for the others (#536, ADR 0019 row 21). Before, one number was for both, and by sound no other robot could read a key that its vehicle steers by. A command's is finite, or its Io is refused at load | One number is the staleness limit and the grace period. A command without an end would outlive the node that wrote it |
| 6a | **D** The output Io decides what is safe for a command that nobody commands. The Core says only which commands somebody commands now. Dec 21, revises a `failsafe` in the key's declaration | Processing commands is the Io's responsibility. What is safe differs by vehicle, and one value per key cannot say "hold what you have" |
| 6b | **D** `stop` and `on_stop` cannot write a port: they get a `ReadContext`, which `TickContext` adds writes and children to. Dec 21 | A brake written there was the second write of its tick, and refused. Now it does not compile |
| 7 | A plugin exports two C symbols through `POSEIDON_PLUGIN`: the ABI number and the registration function | The Core refuses a stale plugin before it runs its code |

## Engine

| # | Decision | Why |
| --- | --- | --- |
| 8 | `engine.tick(now)` latches inputs, ticks the tree, sends commands and hands over the events. The caller owns the clock and the wait | Tests and the headless flight run as fast as they like and repeat exactly |
| 9 | One read rule for every key: the value while younger than `max_age_s`, then unset | Stale telemetry and command grace are the same line |
| 10 | **D** Every command is released when nothing flies any more: at the operator's stop, and after the last tick of a tree that none follows. Dec 21, revises "held for `max_age_s`" | A stop takes effect on the next tick. The fallback tree takes over a vehicle under way: row 10d |
| 10a | While a tree flies, command keys are not cleared, but for those of a node that is stopped: row 10f | No clearing step. `max_age_s: 0` is "cleared every tick" |
| 10b | **D** In one tick a command passes from a node that has ended to the next one that runs, and the last write is sent. Two writes are refused while the first writer runs, or when the two are under different children of one `Parallel`. Dec 22, revises "one write a tick" | A step that was over still blocked the next until the tick ended, so two legs in a row failed. Allowing only equal values leaves a hold and then a drive failing. Starting the next child a tick later slows every check |
| 10c | The engine knows a `Parallel` by its name, as the compiler does | A child that writes and ends in its first tick looks the same under a `Sequence`. Without this, a clash would depend on which child is listed first. The Core's composites are the only ones (row 1a), so the name says it all. The check on running writers stays for decorators, which can command a key beside their child or tick it twice in a tick |
| 10d | **D** When a mission fails, every command is released and the fallback tree has its first tick, all in the tick of the failure and before its send. Dec 23, revises **D** of Dec 22: "its last commands hold until the fallback tree writes its own, for their max age at most" | Held, a key that the fallback tree does not write went on for 1 s: a vehicle dived on after its mission had failed for being too deep (#389). Released with the fallback tree a tick later, it brakes for a tick before it turns home. This way does neither. Releasing only the keys that the fallback tree never writes was the other candidate, and misses one that it writes in a later step |
| 10e | A branch that preempts a running node takes its key. If the branch runs on, that node is stopped in the same tick. The engine sees it by the node not having been ticked yet, with no `Parallel` between the two. For the rule itself see S1 | The engine stops a preempted node after its parent's tick. Refused, "battery low, drive home" would fail when it is needed |
| 10f | **D** What a preempted node commanded is released in the tick it is stopped in, unless another node has written the key since. Dec 23 | Left to age out, a key that the new branch does not write went on for 1 s: a vehicle dived on, payload on, after "battery low" had taken over (#416). A branch that says all it means has to know what every other one commands. A shorter max age drops a command that is still meant |
| 10g | Row 10f holds for every stop: by a live edit, and as the mission ends, too. A node that ends by itself, by a throw too, is not stopped and leaves its commands for their max age, as before | One rule. Built first at the end of a tick, and only while the tree flies on: a node stopped as the mission ended was still sent once, and a stop could take away what another node had written since. The price: `Retry` and `Repeat` run their child again a tick later, so if a node below them was stopped, its keys have no command for a tick or more, and a payload goes off and on again |
| 11 | Telemetry age counts from the tick that latched it | An input has no clock to stamp with. #87 is the node's view of it |
| 12 | A bad sample (wrong type, or a key that its Io does not declare as telemetry) is a fault at the next tick | `push` never throws into a plugin's thread |
| 12a | Each Io is made with an `Ingest` of its own, which knows the Io's name and its telemetry. Dec 23, revises "the engine is the `Ingest` of them all" | With one for all, any name was taken: an Io overwrote the key of another in silence, and the fault for an unknown key could not say who pushed it (#379) |
| 13 | A world key declared by two Ios is an error at startup | No rule to pick a winner |
| 14 | Sequence and Fallback are one class, and `memory` defaults to true | They differ by one status. Without memory a list of waypoints restarts its first leg forever |
| 14a | **D** `Parallel` has `memory` too. With false it ticks every child in every tick and counts only what they return in it. Dec 23 | With memory a check beside a drive is asked until it has answered once, and may stop holding unseen |
| 15 | Events are a batch per tick to one `std::function` sink | The smallest thing a recorder or the API can consume |
| 15a | Each time a tree is ticked, one `Visited` event says for every node whether that tick reached it. It comes before the `PhaseChanged` of a handover, so its indexes are those of the tree that ticked. Dec 23 (#483) | A node keeps its last status until it is asked again, so a condition that no branch reaches any more looks as if it still holds. An event for each visited node was the other candidate: in a tree of 1,000 nodes that is 1,000 events a tick, and a recorder keeps 600 ticks. A bit for each node is 125 bytes, and costs that tick about 2 µs |
| 15b | `KeyCleared` says that a key lost its value before its max age: a released command, or a peer's key once no robot gives it. `KeyWritten` says when the value was written, and comes whenever what a node can read of a key changes: also when a peer's value is back with the role of its robot, or is heard again by a quicker way and so is younger than it seemed. To a node it is new only when it arrived anew. Dec 23 (#484) | Who rebuilds the blackboard from the events, as the failure recorder does, had a released command still in force, and took the value of a peer for newer than it was. A first form told of a peer's value once for each arrival and changed the slot by its age in every tick: two rules, and a rebuild that differed in both cases above. So a peer's value now comes with the time it was written, not its age |
| 15c | `PhaseChanged` and `Edited` carry the tree that later node indexes are of. Dec 23 (#484) | Every listener keeps trees of its own and has to know which one the engine means. The API's flight and the track still do (#503). The engine shares the one it ticks, so nothing is copied |
| 16 | `TreeDef`, the compiler and the composites live in `core_engine` | The registry is in Forge. A library per file is a part with no job |

## Loader and the standard plugin

| # | Decision | Why |
| --- | --- | --- |
| 17 | The loader takes every `.so` in the plugin directory and below, in path order. The directory is `$POSEIDON_PLUGINS`, else `lib/poseidon/plugins` beside `bin/`, or the one beside it that the platform file names (ADR 0016, row 24a) | A mount needs no special name and can have folders. Tests point the Core at the build tree |
| 18 | The Core refuses to start when any plugin is refused | A robot missing a behavior fails on the bench, not mid-mission |
| 19 | Retry and Repeat are one class, as are Inverter and the two Force nodes | Each pair differs by one status |
| 20 | Retry and Repeat run the child again on the next tick. `times` counts runs: `Retry times: 3` is three in all | A child that fails at once cannot spin inside a tick. One meaning for both |
| 21 | Guard fails while its condition is false | A Fallback can then pick the alternative |
| 21a | A number has guards of its own, `GuardAbove` and `GuardBelow`, each with a required `value` and `limit`. Dec 23, instead of `above` and `below` on `Guard` (#454) | On one node every port had to be optional, so a guard with nothing to ask could be refused only by a rule in the compiler. Required ports refuse it, and fail on a missing number with a fault, without any code for it. `limit` is a port, so a subtree can take it as an input, which a field of a struct cannot |
| 22 | OneShot remembers for the rest of the mission. Stopped midway, it runs again | Its result is a `State` that lasts the mission |
| 23 | `plugins/example` is the template to copy, the plugin CI mounts and the second plugin in the loader tests | A copy of the standard plugin is refused for its duplicate names |
| 24 | A plugin's tests load the built plugin into the real engine | Timeout and Guard only mean something with the engine stopping the child. An author without a Core has `NodeTest` for one node |

## Small calls, confirmed by Devon on Dec 22, 2026

**D**, each one.

### Commands and the control nodes

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | A second running node writes the command of the first, in another tick | Refused at its first write, with a fault that names the node that has the key. A running node keeps its command until it ends, is stopped, or the command is older than its max age | Only the writes of one tick are compared, as built until then, and two behaviors steer one vehicle in turns |
| S2 | How a `Parallel` is told "any" or "some" | A count: `successes: 1` is any, `successes: 2` is two, left out is all | A mode by name, or a list of the children that must succeed |
| S3 | A `successes` above the number of children that comes from a key, which the compiler cannot see | The node fails at that tick, with a fault that has both numbers | Read as all |
| S4 | Two children end in one tick, and the first decides it | The rest are not ticked in that tick | Every child is ticked, then the results are counted |
| S5 | How a `Parallel` is told to end on a failure | A count, `failures`, beside `successes`. One it cannot reach changes nothing | A child marked as the one that ends it |

### The loader and `NodeTest`

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S6 | Which of two plugins that clash on a name is refused | The second in path order, the plugin folder's own files before those in folders below it, so a mounted plugin is blamed and not a shipped one. The Core does not start either way, and names both files | Refuse both, though most often only one has to change |
| S7 | A port that is a key by default, not set by the test | No value, so a node that needs it fails with a fault, as in the Core. A test of `LocalMoveToWaypoint` sets the position and the yaw too, not the target alone | 0, so a test sets less and a node that forgot its telemetry passes |
| S8 | `get` on an output that the last tick did not write | Throws, and `wrote` asks. To stop a vehicle a node stops writing, so a test must see that | The last value ever written |
| S9 | `resume` on a node that is `Running` | No `on_stop`, as when the Core dies. For a mission that failed around the node, the test calls `stop` first | It stops the node, and a crash cannot be tested |
| S10 | `resume` on a node that had succeeded | The next tick starts a new run, as under `repeat_on_resume` | It throws, as the Core does not tick a finished node again without that setting |
| S11 | Inputs after `resume` | They keep their values, as if written again just before the next tick | None has a value, as in a Core that has just started, and each test sets them again |
