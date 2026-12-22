# ADR 0009: One node contract, one Io contract, and a tick the caller drives

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

What the engine promises a node is `docs/semantics.md`. This is why.

## Forge

| # | Decision | Why |
| --- | --- | --- |
| 1 | One `Node` contract, `tick` and `stop`. A node derives from `Action`, `Condition`, `Decorator` or `Composite`, and a parent calls `ctx.tick_child` | The engine ticks one thing, composites need no private API, and the base says how many children |
| 2 | The engine, not the parent, stops a running child that was not ticked again | A decorator or composite cannot forget to |
| 3 | A node's settings, such as Sequence `memory`, are input ports | One mechanism for literals, keys and the catalog |
| 4 | A node reaches a world key through a port whose default is a `$key` | The default is the requirement and the access path, and a tree can rebind it, say to a peer's position |
| 5 | One `Io` contract for input, output or both | The simulator and a bridge are both. An input ignores `send` |
| 6 | A key has one `max_age_s`: an older value reads as unset. A command's is finite, or its Io is refused at load | One number is the staleness limit and the grace period. A command without an end would outlive the node that wrote it |
| 6a | **D** The output Io decides what is safe for a command that nobody commands. The Core says only which commands somebody commands now. Dec 21, revises a `failsafe` in the key's declaration | Processing commands is the Io's responsibility. What is safe differs by vehicle, and one value per key cannot say "hold what you have" |
| 6b | **D** `stop` and `on_stop` cannot write a port: they get a `ReadContext`, which `TickContext` adds writes and children to. Dec 21 | A brake written there was the second write of its tick, and refused. Now it does not compile |
| 7 | A plugin exports two C symbols through `POSEIDON_PLUGIN`: the ABI number and the registration function | The Core refuses a stale plugin before it runs its code |

## Engine

| # | Decision | Why |
| --- | --- | --- |
| 8 | `engine.tick(now)` latches inputs, ticks the tree, sends commands and hands over the events. The caller owns the clock and the wait | Tests and the headless flight run as fast as they like and repeat exactly |
| 9 | One read rule for every key: the value while younger than `max_age_s`, then unset | Stale telemetry and command grace are the same line |
| 10 | **D** Every command is released when nothing flies any more: at the operator's stop, and after the last tick of a tree that none follows. Dec 21, revises "held for `max_age_s`" | A stop takes effect on the next tick. The fallback tree takes over a vehicle under way, so there the grace period holds |
| 10a | While a tree flies, command keys are not cleared | No clearing step. `max_age_s: 0` is "cleared every tick" |
| 10b | **D** In one tick a command passes from a node that has ended to the next one that runs, and the last write is sent. Two writes are refused while the first writer runs, or when the two are under different children of one `Parallel`. Dec 22, revises "one write a tick" | A step that was over still blocked the next until the tick ended, so two legs in a row failed. Allowing only equal values leaves a hold and then a drive failing. Starting the next child a tick later slows every check |
| 10c | The engine knows a `Parallel` by its name, as the compiler does | A child that writes and ends in its first tick looks the same under a `Sequence`. Without this, a clash would depend on which child is listed first. A plugin's own composite that runs children together has only the check on running writers |
| 10d | **D** When a mission fails, its last commands hold until the fallback tree writes its own, for their max age at most: 1 s for the marine keys. Dec 22 | The other way releases them, so a vehicle brakes for a tick before it turns home |
| 10e | **D** A running node keeps its command key until it ends or is stopped, or its command is too old. A second node that writes the key fails, with a fault that names both. Dec 22, "refuse and warn of misuse" | Two behaviors that wrote in alternate ticks both steered, and nobody was told |
| 10f | A branch that preempts a running node takes its key, in the tick in which that node is stopped. The engine sees it by the node not having been ticked yet, with no `Parallel` between the two | The engine stops a preempted node after its parent's tick. Refused, "battery low, drive home" would fail when it is needed |
| 11 | Telemetry age counts from the tick that latched it | An input has no clock to stamp with. #87 is the node's view of it |
| 12 | A bad sample (unknown key, command key, wrong type) is a fault at the next tick | `push` never throws into a plugin's thread |
| 13 | A world key declared by two Ios is an error at startup | No rule to pick a winner |
| 14 | Sequence and Fallback are one class, and `memory` defaults to true | They differ by one status. Without memory a list of waypoints restarts its first leg forever |
| 15 | Events are a batch per tick to one `std::function` sink | The smallest thing a recorder or the API can consume |
| 16 | `TreeDef`, the compiler and the composites live in `core_engine` | The registry is in Forge. A library per file is a part with no job |

## Loader and the standard plugin

| # | Decision | Why |
| --- | --- | --- |
| 17 | The loader takes every `.so` in the plugin directory and below, in path order. The directory is `$POSEIDON_PLUGINS`, else `lib/poseidon/plugins` beside `bin/`, or the one beside it that the platform file names (ADR 0016, row 24a) | A mount needs no special name and can have folders. Tests point the Core at the build tree |
| 18 | The Core refuses to start when any plugin is refused | A robot missing a behavior fails on the bench, not mid-mission |
| 19 | Retry and Repeat are one class, as are Inverter and the two Force nodes | Each pair differs by one status |
| 20 | Retry and Repeat run the child again on the next tick. `times` counts runs: `Retry times: 3` is three in all | A child that fails at once cannot spin inside a tick. One meaning for both |
| 21 | Guard fails while its condition is false | A Fallback can then pick the alternative |
| 22 | OneShot remembers for the rest of the mission. Stopped midway, it runs again | Its result is a `State` that lasts the mission |
| 23 | `plugins/example` is the template to copy, the plugin CI mounts and the second plugin in the loader tests | A copy of the standard plugin is refused for its duplicate names |
| 24 | A plugin's tests load the built plugin into the real engine | Timeout and Guard only mean something with the engine stopping the child. An author without a Core has `NodeTest` for one node |
