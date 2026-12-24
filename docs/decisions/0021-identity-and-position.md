# ADR 0021: A robot is asked for by its role, and robots share places on the Earth

Dec 22, 2026 · @Devon Reed · status: accepted. Rows marked **D** are Devon's calls: the
answers to the eight questions of the design page, and what Devon added the same day. The rest was
on that page, and Devon raised nothing against it

Amends ADR 0002 (Q4 and v1 change 1) and ADR 0019 (rows 24, 27 and 28, and topic 2). In both,
`kind` is now the role.

```mermaid
flowchart LR
  file["Mission file<br/>role: scout"] --> core["Core"]
  plugin["Platform plugin<br/>what the vehicle is"] -->|"an ordinary shared key"| core
  core -->|"role, name, latitude and longitude"| peer["Another robot"]
  local["Metres from its own zero"] --- core
```

## Who a robot is

"What is that robot?" is four questions, and each has its own answer:

| # | Question | Decision |
| --- | --- | --- |
| 1 | What is its job? | **D** The mission it flies says so, `role: scout` in the mission file. A mission asks for a peer by role |
| 2 | What is it called? | Its platform file says so (ADR 0012 row 14). For an operator, and a mission that means one robot |
| 3 | What is it? | **D** Its platform plugin says so, as a marine type in an ordinary shared key, never the Core. It is the `type` in `platform.spec` (ADR 0016, row 21b) |
| 4 | What can it do? | **D** The Core works it out from what the robot shares and which missions it accepts. No list by hand. Nothing to build before tasking (#52) |
| 5 | No mission, or the fallback tree flies | **D** The mission's role is dropped: a role announces that the robot takes part, and it no longer does. At first a fallback tree could give a role of its own. Since Dec 23 one with a `role` is refused: a robot in trouble takes no part in a team (#453) |
| 5a | A peer that goes silent | It keeps the last role it was heard with |
| 6 | A role that nobody has | Logged, with the roles that were heard, so a misspelled one is not silent |
| 7 | Reading a key of several peers | **D** A binding may name a role, beside "the newest" and "one peer": with two chasers, the newest position may be the wrong robot's. A mission can also read the latest of every robot, each with its role, because the freshest is not the only good one. That is the collection port of ADR 0002 (Q3) |

Served today: the role in the mission file, in `execution/state` and in what a robot says over its
links, and a binding that names a role, `$peer.scout.nav.geo_position`, which reads the newest (rows 5a
to 7). The latest of every robot, and one that is named, come with #49. A role gives no rights: who may
command is ADR 0003, where a principal's role is another thing.

## Where a robot is

| # | Question | Decision |
| --- | --- | --- |
| 8 | A place in a mission | **D** Latitude and longitude in degrees, or metres from the robot's zero: most missions are planned in degrees, and some behaviors are local by nature. A behavior takes what it needs, so `ToLocal`, the converting node that the page had, is not built. There are two simple behaviors for it, a global and a local one: ADR 0016 row 6c |
| 9 | How deep | **D** A mission gives a depth or a height above the seabed, both in metres. The height is a key of its own, `nav.altitude`. `nav.depth` stays. How a mission writes the two: ADR 0016 row 6f. A contact has no depth yet |
| 10 | Headings and yaw | **D** Radians, clockwise from true north, in missions, keys and plugins. The keys get new names, so that an older plugin is refused and not misread |
| 11 | The yaw of a waypoint | **D** The way the vehicle faces on arrival. It drives there as it likes and then turns. One that cannot turn on the spot refuses a yaw, until it can line up on the way |
| 12 | GPS corrects a vehicle that drifted | **D** Its local and its geo position jump together. The zero never moves while the Core runs |
| 13 | Metres sent to another robot | **D** A type can be marked "stays on this robot". The Core then refuses at load to share it, and names the geo type. With #51 |
| 14 | How sure a position is | **D** One number in metres in a key of its own: the true place is within it 95% of the time. Left out: unknown. Built with its first reader |
| 15 | The zero of a HoloOcean world | Once, in the bridge's world file, not in each Core's platform file |

Rows 8, 10 and 11 are built: how a vehicle turns at its waypoint is ADR 0016 rows 19a and 19b. Row 9 is #325,
and the lined-up approach of row 11 is #324.

## Instead of

| Alternative | Why not |
| --- | --- |
| `kind`, any word in the platform file | Its own examples were a type (`auv`) and a job (`scout`). Two owners who read it differently find nobody |
| A fixed list of vehicle types | The Core would know vehicles, and no step of the first team's mission asks for a type |
| Metres shared between robots | With zeros 500 m apart, one contact put the chaser 500 m off. In degrees it was within a metre |
| One zero for all robots | Works at one site, as long as every file agrees |

## Revisit when

- A behavior can take metres only, and a mission has degrees for it: then the node of row 8 is worth it.
- A robot has two jobs at once.
