# ADR 0014: A failed mission hands over to a fallback tree, and a stuck Core ends itself

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

ADR 0007 replaces rows 1 to 3 and 16 to 21 when it is built. Rows 6 and 9 stay (ADR 0006).

```mermaid
flowchart LR
  mission["Mission"] -->|"root fails, or the time limit passes"| fallback["Fallback tree"]
  mission -->|"succeeds, or stop()"| idle["Idle: nobody commands"]
  fallback -->|"ends either way, or stop()"| idle
```

![The fallback flight: the mission runs out of time on the third side of its square, and the vehicle comes home](../site/guide/fallback-track.png)

## Failure

| # | Decision | Why |
| --- | --- | --- |
| 1 | `engine.set_fallback(tree)` keeps a compiled tree. A failed mission hands over to it in the same tick, and nothing the mission commanded is sent any more (ADR 0009, row 10d). Its nodes are made before the mission starts, and a mission whose fallback tree cannot be made is refused | No disk, no compile and no constructor that can fail at the moment it is needed. On the next tick, as built until Dec 23, the vehicle still got the commands of the mission that had failed |
| 2 | Nothing follows the fallback tree, a success or `engine.stop()` | The last rung is idle: nobody commands, and each Io does what is safe |
| 2a | **D** Dec 23: a mission file can say `fallback: none`, and then its failure leaves the Core idle. It is the only value, and a mission used as a node adds nothing. Before, only the platform file could do without a fallback tree, for every mission on it (#453) | The fallback tree is one simple tree for a disaster that nobody planned for. What can be planned for goes in the mission, and some missions are better off with the platform alone. A mission that names its own tree would be a second plan in a second file |
| 3 | `engine.start(tree, replace)` returns false while a mission runs, unless `replace`. The fallback tree never blocks a start | The start policy is one argument. An operator's new mission is the way out of the fallback |
| 4 | `engine.set_time_limit(seconds)` stops a mission that overstays, and it has failed. The fallback tree has no limit | A mission with no Timeout must still end. "Hold here until told" is a fair fallback |
| 5 | A `PhaseChanged` event marks each handover | Node indexes restart with every tree, so a recorder must know whose they are |
| 6 | The guard is a Condition, `PlatformReady`, first in a Sequence without memory. Behaviors do not fail by themselves when the platform disengages | One node covers takeover and low battery, with no engine rule to learn. A tree without the guard keeps its meaning |
| 6a | **D** What can be planned for goes in the main tree, a low battery too. The fallback tree is one simple tree for a disaster that nobody planned for. Dec 23, replaces the low battery in row 6: until then it failed the demo's mission, and the fallback tree came home (#455) | A plan can go on, or choose the place to go to. The fallback tree knows nothing of the mission, so it is no place for what the mission expects |
| 7 | The operator's stop in the simulator is the setting `stop_at`: from that second the platform halts, surfaces and disengages. Fault injection is the platform file: a small `battery`, a low `max_speed`, or `stop_at` | The same override path as a flat battery, and a headless run has no operator |
| 8 | The platform file's `core:` map holds the Core's settings | It is already the one configuration file |
| 9 | `max_seconds` is a `core:` setting, above 0 | Every mission flown on that file shares it. `.nan` was no limit and `-5` failed every mission in its first tick, and nothing said so (#395) |
| 9a | Dec 23: a served Core and a headless flight each name, once at the start, the `core:` settings that only the other one uses, and `number` without `links` | One platform file serves both, so such a setting is no mistake and is not refused. It is not silent either (#395) |
| 10 | The headless flight exits 0 only if the mission itself succeeded | A script must tell a mission that did what its tree says from one that failed. One that came home by its own plan has succeeded (row 6a) |

## Time

```mermaid
flowchart LR
  tick["Tick thread"] -->|"beat, once a tick"| dog["Watchdog thread"]
  api["API thread"] -->|"beat, five times as long"| dog
  dog -->|"two looks, no beat"| abort["abort"]
  abort --> platform["Platform: command timeout"]
  abort --> restart["Container: restart"]
```

| # | Decision | Why |
| --- | --- | --- |
| 11 | A thread in `poseidon-core` aborts the process 1 to 1.5 times `watchdog_seconds` after the last tick. Default 2, from 0.5 to 3600, no off switch. It watches the API's thread too, for five times as long (ADR 0008) | A hung tick commands nothing and applies no stop. Only another thread can act, and all it can safely do is end the process |
| 12 | It looks twice, half the limit apart, and needs both looks to find no beat | A suspended process wakes with its watchdog thread first |
| 13 | It is made before the engine, starts counting at the first tick, and guards the headless flight too | A slow start is no hang. A node whose stop blocks at shutdown is. A hung flight in CI fails in seconds |
| 13a | Told to end, the Core stops the mission under the tick's limit. Then it closes the API, waits for the disk and destroys each `Io`, for five times `watchdog_seconds` at most: longer than that, it says so and aborts | The vehicle is safe by then, so a slow save is worth the wait. A Core that never finishes closing must still end |
| 14 | A tick that runs past its period skips the ticks it ran over, and raises a fault, `the tick overran its period: N skipped` | Catching up sends a burst of commands built from one stale reading |
| 14a | The first tick of a served Core skips the same way and raises no fault, also when it flies the fallback tree after a restart (#327) | Until that tick has ended the Core is still starting and answers only who it is. A slow start is no hang (row 13), and no overrun either. Tried and not enough: a clock that starts as the first tick wakes, because the first publish can be slow too. A test that ignores the count hides the fault from the test, not from the operator |
| 15 | A served tick's time is the steady clock's at its start. The headless flight counts ticks, unless the core setting `real_time` gives it the same clock: an Io with a thread keeps the time of its device | An age, a Timeout and the time limit count seconds whatever the ticks did. A flight with no clock repeats |

## Restart

```mermaid
flowchart LR
  fly["mission flies<br/>record: 0 route@…"] -->|"crash, kill,<br/>watchdog"| boot["Core starts,<br/>finds the record"]
  boot -->|"restart 1 to 3"| on["fault + mission goes on<br/>record: n route@…"]
  boot -->|"restart 4,<br/>or it cannot go on"| back["fault + fallback tree<br/>record: 0 route@… fallback"]
  boot -->|"restart: idle"| idle["fault + idle<br/>record: 4 route@…"]
  back -->|"crash: 3 restarts more"| back
  back -->|"restart 4"| idle
  on -->|"ends, or a stop"| none["no record"]
  on -->|"up for an hour"| steady["record: 0 route@…"]
  on -->|"fails"| back
  idle -->|"crash, kill"| boot
  idle -->|"a new mission"| fresh["record: 0 other@…"]
```

| # | Decision | Why |
| --- | --- | --- |
| 16 | The record is one file, `interrupted` in the `state` folder: a count and the revision that flies, `route@` and its 64 digits, the word `fallback` where the fallback tree flies for it, and a count of 4 where a restart left the Core idle (row 18a). A mission with live edits stands there by its name alone, as its edits are on no disk yet (#293). Behind either stands `none` if the mission says `fallback: none` (row 2a), so a restart knows it without the revision. Without `state` nothing is kept | By then the name can mean a newer save, or be deleted. A hash is still what flew, so a restart goes on with it. Until Dec 23, 2026 the record had the name only: the Core needed to know that something flew, and what to call it |
| 16a | Behind that line, in the same write, stand the arguments of the start, the mission's own keys, and for each node how it ended and its `State` members, as YAML. A mission with live edits has none, and neither has the fallback tree, which starts from its beginning. The restart fits all of it to the types of the tree again. What does not fit, or cannot be read, is a reason not to go on, and `restart_note` says which | One write, so that the progress is never beside the wrong mission. YAML, because the platform and mission files read and write every value that a port can have already, and a person can read the file |
| 16b | The progress is looked at once a second, and at once when a node has ended, unless it has changed within the last second. It is written when it has changed. The disk thread makes the text | A finished step must not run again, so its end cannot wait for the second. A tree whose nodes end in every tick would write ten times a second. The price: a crash can take back up to a second, and a step that ended in it runs again. And the record shares the disk thread with saves (row 17a): where a write takes a quarter of a second, one of eight saves in flight was not confirmed in time. Text that is not UTF-8 is a fault, and the `State` is saved with its first value and the key is left out, as YAML would change its bytes. It also changes characters that stand for nothing, such as U+FFFF, to U+FFFD, which is left as it is |
| 17 | It is there while the mission or the fallback tree after it flies, and while a restart has left the Core idle (row 18a). The one thread that writes in the `state` folder (row 17a) writes it, synced, and a start, a stop or a live edit is answered once it is written, or has failed to be, which is a fault. A write that takes more than 1 s, or half of `watchdog_seconds`, counts as failed, also when nobody waits for it, as for the progress in flight. One that failed is tried again each second, and once more when the Core is told to end. That is one fault until a write succeeds, which the log says. A disk that is late at every write in flight has one fault that stays, and one that is late now and then has a fault for each time | A slow disk does not hold up a tick. After the reply, and without that fault, a power cut finds what the client was told. The summary can be a disk write ahead of it |
| 17a | **D** Dec 23: one owner of everything saved. The rest of this row is the agents' call. One thread does all that is done on the disk of the `state` folder after the start: the record, saves, deletes, and reading a revision. The record goes first. For its reads and its save or delete, a request waits as long as for the record, in all and not for each file, and is then answered `NOT_WRITABLE`. What had not begun is dropped, and the reply says that nothing changed. What had begun is finished, and the reply says "not confirmed": to do it again is safe, and tells. Until it is over, a start of that mission, or an edit if it does not fly, is refused: a late save drops the edits, and a late delete takes the name. What was read is kept, so a mission of many subtrees gets further with each try. While the disk hangs, the next request is refused at once. The start itself waits as long as the disk takes, as nobody waits for a reply then | Until then the API thread wrote the library itself, and the record had a thread of its own. A disk that hung in a save held the API thread, so the watchdog ended the Core, in flight too (#375). What was tried on the way is below. The price: while the disk hangs in a save, the record waits as well, which is a fault. Told to end while it hangs for good, the Core aborts with the mission still on record, and the next start goes on with it |
| 17b | A Core with links counts its starts in a second file, `starts`, so that other robots can tell a restart from an old message (ADR 0019, "Run"). The thread of row 17a writes it, after the record, and it is asked for once the Core has decided what flies after a restart. Nothing waits for it: a disk that hangs or refuses keeps no link closed and no tree from flying. A write that failed is tried again each second and is the same fault as for the record. One that hangs is a fault after the time of row 17, and a Core told to end then takes the time of row 13a and aborts, also when idle | Row 16 counts something else: it begins again at 0 with each new mission and after an hour, so it cannot name a start. The number is known before it is written, as the last one is read at the start. If it never lands, the next start has the same number, and other robots tell the two apart by age alone. That is worth less than a robot that flies. For the same reason the record goes first: at first the count did, and on a slow disk it took most of the second that a restart waits for its record. The price: a fallback tree that ends the Core as it is made does so before the start is counted. A Core without links writes nothing at its start |
| 18 | A start that finds it raises a fault, `a restart of the Core interrupted mission 'X': ...` | It says why the Core stays idle, if it does, and what to do. The fault goes out before a client can connect again, so `execution/state` has the text too, in `restart_note`, until a mission starts (#320). A restart that could not be counted says that too. A Core that an earlier start left idle points to the log of that start (row 18a). Not the newest fault there: a tick that overran would take its place. The state and the count of faults are in the first answer a client gets: until its first tick has ended, a Core answers only who it is |
| 18a | A restart that leaves the Core idle puts the count 4 on record, one more than ever fly, until a mission starts. Every start until then stays idle and says so. Only the first says why, in its fault, its log and `restart_note`. An hour up does not take that count back | One more restart would otherwise fly the fallback tree of a vehicle that has been idle, perhaps on deck. Until Dec 23, 2026 the record had the word `idle` and the reason in place of the count, and a disk that refused that had the record removed. It was a second kind of record for one sentence. The price: where the disk refuses the 4 too, the next start goes by the old record (row 20a). And a record from before, with the word `idle`, cannot be read any more: such a Core flies the fallback tree once after the update |
| 19 | `restart: resume` (the default) goes on with the mission, `restart: idle` waits. The setting is refused without `state` | ADR 0007, row 2. Until Dec 23, 2026 the default was `fallback`, which flew the fallback tree. Without `state` a restart knows of no mission, and the setting did nothing |
| 20 | **D** A mission goes on after three restarts in a row, and at the fourth the fallback tree flies. That is flown again after three of its own, and at the fourth the Core stays idle. A mission with `fallback: none` goes on after three restarts too, and then the Core stays idle. A new mission counts from 0, and a Core up for an hour starts the count again. Time switched off does not count | A tree that ends the Core within the hour must not fly forever. A vehicle told to hold keeps holding over rare restarts, days apart. That the fallback tree counts anew is the agents' call: it is another tree, and the restarts say nothing about it. Tried on paper: one count for both, which left a fallback tree that followed two restarts with one. The price: a tree that takes more than an hour to end the Core is flown again each time |
| 20a | **D** Dec 23, 2026: the Core tries to write the count for as long as any reply waits for the disk, a second at most (row 17). Then a tree flies, whether the write succeeded, failed or hangs. A write that failed is a fault and is tried again (row 17). An agent's default until the maintainer has answered: that tree is then the fallback tree, and the mission does not go on | The usual failure is a single one, a crash or a bad disk, and the vehicle comes home from either. Before, nothing flew until the count was on the disk, so that a tree which ends the Core could not be flown for ever. That guarded against two failures at once, and with a card that had become read-only one crash left the vehicle idle where it was. Such a disk also keeps the record of a mission that was stopped, and after a clean end that mission still looks interrupted. So the refused count is the sign that the record may be old. Built first: the mission went on all the same, and so would one that was stopped, perhaps on deck. The price: a real crash with a bad disk ends the mission, and every later start flies the fallback tree, also one that ends the Core. A healthy disk that is only slow at boot, over the second, ends the mission too. The way out is to repair the disk, or `restart: idle`. A mission with `fallback: none` leaves the Core idle there. **What stays open**, an agent's default too: a disk that refused the last change and is healthy at the next start leaves an old record that looks like any other, and the Core goes by it. So a mission that was stopped goes on, one that had failed goes on from older progress, one with a live edit goes on as it was before the edit, and one that a restart had left idle goes on. The Core cannot tell that from a power cut. The disk was a fault in flight. Nor can it tell a power cut at sea from one on deck: a vehicle that lost power in flight goes on with its mission when it is next switched on, wherever it is then, with a healthy disk too. The way out is `restart: idle` for a vehicle that is worked on, or to delete `interrupted` |
| 20b | The tree that a restart flies, the mission or the fallback tree, waits for the telemetry that a required input of one of its nodes reads, for 10 s at most, and then flies all the same. The engine holds it: the state is already `RUNNING`, or `FAILED` with the fallback tree, and no node has a status. `restart_note` names the keys that were missing at the start, and a fault those that never came. A stop ends the wait. A headless flight with `real_time` waits as long for its mission's keys (#70) | An Io that hears its device from a thread has no telemetry at the first tick, and the fallback tree failed there. At first each Io was to wait in its constructor, as `holoocean` did for 2 s: a rule for every author, with a bound of each one's own. A wait for every key of the platform would last to the end wherever one is never set, such as `nav.geo_position` without an origin. The price: a key that is seldom written, in a branch that may never run, costs those 10 s at a restart. Until Dec 23, 2026 the wait was in `main.cpp`, with the Core idle, and a note that followed the keys. Once a restart goes on with the mission, a save, an edit or a clean-up in those 10 s would each have needed to know that a mission is about to fly |
| 21 | SIGINT and SIGTERM remove the record of what flies, and not that of a Core left idle. That holds from before a restart decides what flies: until Dec 24, 2026 a Core that was told to end while it did so kept the record | The Core was told to end. Nothing was interrupted. A reboot of the computer is such an end, and must not make the Core forget that a mission was interrupted |
| 22 | `deploy/compose.yaml` has `restart: unless-stopped`, a fallback tree, a time limit of an hour and a `state` volume | The abort is only useful if something follows it. Docker counts `on-failure:5` over the container's life, so the sixth failure of a long mission left no Core, and one that ended cleanly, as in a reboot, stays down under `on-failure`. The Core bounds its own loop (row 20). One that cannot start tries again, in the end once a minute |

What it leaves out: #125.

## Tried and replaced

On the way to one thread for the disk (row 17a):

| Tried | What did not work |
| --- | --- |
| "Nothing changed" for every refusal, with a late save or delete taken back afterwards | To bring back a deleted name takes a new file, and on a disk that was full by then the mission was lost. While that was tried again each second, nothing could be read. A disk too slow for the limit could never save at all |
| 1 s for each file | A mission of 16 subtrees on a slow disk held the API thread until the watchdog ended the Core |
| 1 s for each request, and what was read is forgotten | Each try read the same files again, so that mission never started |
| The same limit while the Core starts | One slow write, and a hand-written mission was refused until the next start |

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 13a: closing has five times `watchdog_seconds`, 10 s by default, once the vehicle is told that nobody commands. `docker stop` waits 10 s too, unless told otherwise, and then kills, so a longer watchdog alone gives a slow disk no more time there.
- Row 15: a headless flight for an `Io` with a thread sets `core: { real_time: true }` in the platform file.
