# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it. The ones
Devon confirmed on Dec 22, 2026 are under "Small calls" in the ADRs.

A new row goes in the table of its topic. A new topic gets a table of its own.

## Roles

| Question | Taken | The other way |
| --- | --- | --- |
| What a `role` may be | 1 to 64 letters, digits, `_` and `-`, as a tree's name, so it can stand inside a key | Any text |
| Whose `role` counts | That of the tree that was started. A tree used as a node adds none | A subtree with a `role` is refused |

## Keys of other robots

| Question | Taken | The other way |
| --- | --- | --- |
| How a mission names another robot's key | `$peer.<role>.<key>`, the sketch of the review page. The port says how many it takes: a plain one the newest, and later a collection port every robot's (#49) | A map in the port, such as `{ from: scout, key: nav.geo_position }` |
| How it will name one robot, and any robot (#49) | `$peer.@auv1.<key>` and `$peer.*.<key>`. A role cannot have `@` or `*`, so neither can be mistaken for one. Both are refused until they are built | A word before each, such as `$peer.role.scout.<key>` and `$peer.name.auv1.<key>` |
| Which keys of another robot a mission can read | Those that an Io of this robot shares too, as that gives the type. A vehicle that only listens to contacts has to declare them as shared as well: its Io adds `marine::detector()` and pushes nothing (#530) | The type comes from the port, and the first value that does not fit is a fault |
| A robot whose mission ends, while another reads its key by role | The key reads as nothing in the next tick, as the robot has no role any more | It stays until its max age |
| Which robots `team.peers` lists | Every one that has said who it is since this Core started, in reach or not, and two with one number not at all. One that only others hear has its number, its path and what it flies, but no name or role yet | Only those whose name is known |
| How long another robot's `nav.geo_position` is good (#536) | 60 s, so that a few frames by sound may be lost. A vehicle at 1.5 m/s is then up to 90 m from there. A node can ask for a younger one, as it reads the age | 1 s, as on its own vehicle: by sound it is never read |
| How long another robot's `detector.contact` is good (#536) | 60 s, as its position, and as old as `TagContact` goes by. A vessel at 1.5 m/s is then up to 90 m from there | 1 s, as on the scout itself: one lost frame of a link with `every: 0.5` leaves a gap |
| How often a robot tells its name, role and list of keys before they go last (ADR 0019, "What it took to send a name in parts") | Five times after a meeting or a change. With 30% of the frames lost two robots know each other's name after 78 s on average, and a contact by sound is as fresh as without them once that is over | Three times: the contact is read in turn sooner, and one of 40 pairs knew the name only after half an hour |
| How exact another robot's position and contact are (#538) | Latitude and longitude 6 decimals, 0.1 m. Course 3, 0.06 degrees. Speed 2, 1 cm/s. A contact then takes 20 bytes at the most, of the 21 there are in a frame of 32 | 5 decimals, 1 m: a byte less, but only within 10 degrees of the equator or of Greenwich and beyond 134 degrees of longitude |
| What a robot says of its mission | Idle, running or recovering | How the last one ended too, so that a team knows a scout that has succeeded from one that failed |

## Links

| Question | Taken | The other way |
| --- | --- | --- |
| Where a robot's links stand in the platform file | Under `links`, by name, each with its `type` | At the top beside the Ios, where a link and an Io could have one name |
| Links in a headless flight | Stay closed, and the Core says so. Such a flight mostly runs as fast as the machine can, and with `real_time` it is for the bench | Open when `real_time` is set |
| Links of the simulator that speak at once | Do not disturb each other | Both frames are lost, as on a radio without turns |
| What goes first on a slow link when a robot has something new to say of who it hears (ADR 0019, row 36) | That beacon, in one frame of four. With one frame in five lost, sixteen robots meet by sound after 659 s in place of 1442 s. Values lead in 50 to 62% of the frames when one in five is lost | Values keep 75% of the frames, and what changes in the team is known later |
| How often a shared key that nobody is known to read goes first in a frame, while another key is read (#51) | One frame of 16, as beacons that nobody is known to need. By sound the read key is then 12.3 s old on average, not 10.8 | One of 8: 13.8 s. Never: in small frames such a key is never sent |
| When a robot counts as lost on a link that loses frames (ADR 0019, row 13) | When its loss leaves that many turns empty once in 100,000 times: 5 turns at one in ten, 17 at one half, 34 at the most | After three turns whatever the loss. A death is known sooner, and a robot that lives is taken for lost now and then: half of the time by sound with half of the frames lost |
| What a robot said of hearing another, once that one no longer hears it (ADR 0019, row 30) | It is in doubt until a newer word, so a dive is known after 3 s. A direction that still works is only the last resort until then, 55 s where the word comes by sound | It counts until then, so a radio lost both ways is still used for 23 to 90 s |
| What the node `StaySilent` does when its time is over (ADR 0019, row 31) | The robot speaks, and the node runs on until it is stopped. So a `Parallel` over it and a leg ends with the leg | It succeeds, which would end such a `Parallel` before the leg is done |
| How long a robot may be silent | A day at the most, with one last word. A longer silence says a new one | Without end, and the others never take it for lost |

## Starts and arguments

| Question | Taken | The other way |
| --- | --- | --- |
| A `$key` as a start's argument, such as `center=$nav.position` | Refused: an argument is a value. A key is read again at each tick, so "here" would move with the vehicle | Taken, as a node that uses a subtree may |
| The size of a start, with its arguments | 64 KiB, as a save, also when every field is written out. A list of about 2,000 points | 256 bytes, as before (ADR 0012, S5), which is too few for a list |
| A start of the mission that already flies, with other arguments | Refused as busy: stop it first | It answers "already running", or flies again with the new ones |

## Replies

| Question | Taken | The other way |
| --- | --- | --- |
| The largest reply of each operation | 16 MiB for what grows with the library, which has no limit of its own: the node catalog, the list and a delete. That is 256 saved trees whose interfaces are as large as a save may be, or some 140,000 revisions. As much for the record of a failure. 8 MiB for a tree, the mission's state and the values of keys, 1 MiB for the types, the keys and a file, 128 KiB for an edit, 64 KiB for a save and a start, 256 or 512 bytes for the rest | One limit for all, or pages for the long ones |
| What the refusal of an unknown port lists (#467) | The ports that a mission gives, by name, and how many more default to a key: `no port 'levl', only: target, yaw, radius, speed, level, and 9 that default to a key`. All unknown ports of a node are on one line, and a start says the same of its inputs | Every port by name: 14 for that node, and the one looked for is among nine that a mission seldom gives |

## Values of keys

| Question | Taken | The other way |
| --- | --- | --- |
| How a client follows the position or the battery | It asks again, as often as it wants a value. The Core keeps no list of who follows what | A client names keys and a rate once, and the Core sends until the client says stop or goes silent |
| Who may read them | Anyone who reaches the Core, as every other read | Only who the authority file lists |

## Trees

| Question | Taken | The other way |
| --- | --- | --- |
| An earlier branch starts to drive while a later one still drives, such as "battery low, drive home" before a survey | The earlier branch gets the command. If it runs on, the survey is stopped in the same tick (ADR 0009, row 10e) | It is refused like any second writer: it fails, or drives a tick later |
| A `Parallel` with `memory: false` over two steps that end in different ticks | Each step that has ended begins again, and it succeeds in a tick in which enough succeed together | A step that has succeeded stays done, and only a check is asked again. The Core would have to treat an action and a condition differently |
| One child of a `Parallel` ends, and in that same tick another gives the same command for the first time | The other child fails, whichever is listed first. One tick later it may drive | It may drive at once, but only if it is listed after the one that ended |

## Saved state

| Question | Taken | The other way |
| --- | --- | --- |
| What a save must leave free on the disk of the `state` folder | 64 MiB and 1,000 files, for the record of what flies | A setting in the platform file |

## Restart

| Question | Taken | The other way |
| --- | --- | --- |
| How long a restarted Core waits for the telemetry that the tree it flies reads | 10 s, fixed, and then the tree flies without it (ADR 0014, row 20b) | A setting under `core:`, or no end to the wait |
| How long ago a mission or its fallback tree may have flown for a restart to go on with it | 5 minutes, fixed: longer than a computer takes to start again, shorter than a recovery (ADR 0014, row 20c) | A setting under `core:` |
| How often the fallback tree flies after restarts in a row (ADR 0014, row 20) | Three times, whatever the mission before it had | One count for both, which leaves it what the mission did not use |

## The record of a failure

| Question | Taken | The other way |
| --- | --- | --- |
| How much memory the record of a failed mission may take | 32 MiB as counted, up to 41 MB of memory as measured, and as much again for the mission that flies. A robot with 100 keys keeps its whole minute in 22 MB (ADR 0022, row 14c) | Less, and a shorter record where values are large, or a setting under `core:` |
| Whether a fallback tree that fails is recorded too | No. The record of the mission before it stays. A fallback tree that flies because the Core restarted has none before it, so if it fails there is no record at all (ADR 0022, row 14b) | A second record beside the first |
| Who may read the record | Anyone who reaches the Core, as every other read | Only who the authority file lists |

## Poseidon C2

| Question | Taken | The other way |
| --- | --- | --- |
| Who can open the page (ADR 0022, row 5) | Only the machine it runs on, until names are proven (#56) | Anyone on the network, who then commands the robots |
| Where it is | http://localhost:8600 | Another port |
| Whether `deploy/compose.yaml` always serves it | Yes, beside the Core | Behind a profile, as the second Core is |
| How often the page reads every value of every robot | Twice a second (ADR 0022, row 2g) | Less, for a slow link, or only the robot that is shown |
| How the live tree shows a result that may be old | As the last result, in its color, and one line of text says that it may be old (ADR 0022, row 2r) | The Core also says which nodes each tick visited, which costs a slow link more |
| How exact the coast on the map is (ADR 0022, row 2o) | Rough, 1:10 million, with a line under the map that says so. A better one is #568 | Wait with the map until there is a detailed coast |
| How long a track the map shows | All of it since the page was opened, coarser with time | The last half hour, or a setting |
| What the page does when somebody else edits the mission that you are editing (ADR 0022, row 2an) | It keeps your changes, does not send them, and says what is new on the robot. The way on is to drop yours, which cannot be undone there (#659) | Put both together where they touch different nodes |
| When a robot counts as silent | After 3 s, in which it misses three summaries | Longer, for a poor link |

## Vehicles and behaviors

| Question | Taken | The other way |
| --- | --- | --- |
| A `speed` above the vehicle's top speed | The behavior drives at the top speed, with one fault in a run | The leg fails, as with a depth that is too deep |
| How deep the simulated and the HoloOcean vehicle go | 100 m, the setting `max_depth` of `sim`. Neither world has a limit of its own, and the behaviors need a number | No limit, which `platform.spec` then has to be able to say |
| The name of the turn rate in `platform.spec` and in the simulator's settings | `yaw_rate`, in radians/s, for `turn_rate` in degrees/s: a platform file with the old number is refused, not flown 57 times too fast | `turn_rate`, and a file of before turns too fast in silence |
| The name of a contact's course, now in radians | It stays `course`. It became optional in the same change, so the type `marine.Contact` differs, and a plugin with the old one is refused at load | A new name such as `course_over_ground`, which also tells whoever reads the column in an old track |
| A track of a key with an optional field, such as a contact's course | Taken: an empty cell while the field holds nothing. You had confirmed that a track refuses every optional (ADR 0016, S23), but then no contact could be recorded any more | A contact cannot be listed under `track` |
| Whether the current carries the target in HoloOcean | No: it holds its `speed` over the ground, as the simulator's does, so its area and speed are what the world file says | It drifts like the vehicles, and one slower than the current is carried out of its area |
| Which vehicles of a HoloOcean world have a sound modem | All of them, once the world file has a `modem`, each with a turn of the same length, also without a Core that links by sound | A setting for each vehicle, so that one without a modem takes no turn |
| A HoloOcean bridge and adapter of different versions | Neither understands the other: the first word of each datagram is the wire's version, now `v4`. Both say so | Take the old wire as well, and convert |
| How near a waypoint's `yaw` counts as facing it | Within 0.1 radians, about 6 degrees. No port for it, as for depth | A port `yaw_tolerance` |
| Water shallower than the `altitude` a leg asks for | The vehicle drives at the surface with one fault in a run, and that counts as there | The leg fails |
| The height above the seabed is lost, or the seabed is deeper than the vehicle can follow | The leg fails, and says why. The tree decides what then | Hold the last depth, and warn |
| The simulator's seabed | None unless `seabed` is set, then flat, and it reports `nav.altitude` at any distance | A sensor's range, and a slope |
| When a target counts as tagged (#172) | Within 10 m over the ground for 3 s, by a report of at most 60 s. All three are ports. The vehicle's depth does not count: a mission gives it to the drive | Only at 5 m depth or deeper, as #172 proposed. `TagContact` then is for an underwater vehicle alone |
| A vehicle that leaves the radius before it has turned to its `yaw` | It drives back as often as it takes, with one fault in a run that says to widen the radius. A `Timeout` ends it | The leg fails after a number of tries |
| At the very edge of an area (#402) | Both checks hold, as at the ends of a depth band | Only the inside counts it |
| A vehicle that begins outside the area it should stay in | The check fails in the first tick, and the tree decides, as with a depth band | The check holds until the vehicle has been inside once |
