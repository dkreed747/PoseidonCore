# ADR 0019: Links are plugins, and the Core is the mesh

Dec 21, 2026 · @Devon Reed · status: proposed. Rows marked **D** are calls by Devon, in the design session or in his review of the prototype. The rest are defaults

Replaces ADR 0002 Q5 ("never forwards") and "the link layer picks bearers". The rest of ADR 0002
stands: trees see capacity and never the bearer, topics carry state, demand is per loaded mission.

A prototype decided between the candidates: see "What was measured".

At best every robot reaches every other directly and fast. From there it degrades step by step,
and a robot on its own is a normal state, not a fault.

```mermaid
flowchart LR
  gs["Ground station"] <-->|"Zenoh, by RF"| s2["Scout 2"]
  s1["Scout 1"] <-->|RF| s2
  s2 <-->|RF, when surfaced| uuv["UUV"]
  s2 <-->|sound| uuv
```

Scout 1's contact reaches scout 2 by RF and goes on to the UUV by sound. Scout 2's tree does not
know. When the UUV surfaces the contact comes by RF, and no mission changes.

```mermaid
flowchart LR
  tree["Trees"] <-->|"ports: values with source and age"| team["core_team<br/>peers, readers, order, routes"]
  team <-->|bytes| rf["Link plugin: RF"]
  team <-->|bytes| ac["Link plugin: sound"]
  team <-->|"team/**"| z["Zenoh, built in"]
```

A ground station is a Zenoh client of any Core it can reach, as today. One that has only a modem
runs a Core of its own without a mission.

## Links

| # | Call | Decision |
| --- | --- | --- |
| 1 | What a link is | **D** A new plugin kind in Forge, beside nodes and `Io`. It moves frames of bytes and reports its capacity. It knows no topic, type or route |
| 2 | How many | **D** Any number per robot, each a named entry in the platform file. The name appears in logs, never in a key, a port or a mission |
| 3 | Capacity | The link reports its largest frame, the time between its turns and the time on the way. The Core measures loss, and when it last heard each peer on it |
| 4 | Who decides when to speak | The link. It asks the Core for the next frame when its turn comes, so taking turns stays with the modem and the newest value goes |
| 5 | Too small for everything | **D** What is worth most for each byte goes first: the weight of the topic, times how much newer the reader's copy gets against the max age, times the chance to arrive, over the bytes. A topic declares the weight and the max age. A newer value replaces one that waits. An expired one goes later |
| 6 | Zenoh | The one built-in link. Clients keep using it. A value passed on to it is published under its source's key |

## Mesh

| # | Call | Decision |
| --- | --- | --- |
| 7 | Which link it takes | **D** The best one: the earliest expected arrival. A command that may come too late that way takes every link and path (ADR 0020 row 17). A value never does, since a newer one follows |
| 8 | Who passes a value on | **D** The Core, below the tree. Only the Core holds both the RF and the sound link |
| 9 | Beacons | **D** Each carries its sender's ID and mission state, who it hears and what each link costs: half the wait for a turn plus the time on the way, over the share of frames that arrive. It is passed on where somebody does not hear its source, so every Core holds the same graph |
| 10 | Routes | The shortest path on that graph. It is one function, from graph and destination to the next neighbour, so a better method can replace it |
| 11 | Flapping | A cost is one of 16 steps, each 1.8 times the last. It moves only when the measure is clearly out of its step, and its own Core plans with the same step as everybody else. No Core holds on to an old route by itself: two that did could send a value back and forth |
| 12 | One carrier | A frame names the neighbour that must carry it on. Whoever hears it may use it, nobody else passes it on. So two scouts do not both send one contact to the UUV |
| 13 | A lost link | Nothing heard for three of the peer's turns. Anything heard is a sign of life |
| 14 | No path | **D** The Core keeps the newest copy of each value that a peer it knows of reads, and hands it on when it meets that peer, or one with a path to it. Copies use only room that nothing else wants, and their number is capped |
| 15 | Expiry | **D** Decides what a plain binding reads and what is sent later, not what is kept. Replaces ADR 0002's rule for store-and-forward |
| 16 | Newest | By sequence number within one run of the source, by age between two runs, so a robot that restarts is not ignored. A copy already seen is dropped, and hops are limited |
| 17 | Age | A frame carries the value's age. Each hop adds its own wait and the link's delay, so no clocks need to agree |
| 18 | A modem with a mesh of its own | A link that reaches more peers directly |
| 19 | Lost frames | A value is sent again at growing intervals until a newer one replaces it, on fast links too |
| 20 | What travels | **D** A topic marked as shared, while a loaded mission somewhere reads it |

## Peers in a mission

| # | Call | Decision |
| --- | --- | --- |
| 21 | What an author sees | **D** Peers are data that missions build on |
| 22 | How | The key `team.peers`, a list of `team.Peer`: ID, name, kind, last heard, heard directly or through others, capacity of the path, mission state, who holds control |
| 23 | Out of range | **D** Normal. A peer that goes silent stays in the list with its age. It raises no fault and fails no mission. What the robot then does is up to the mission's author: some robots do not care about peers, a swarm may work to keep them. An author who wants a silent peer to fail the mission marks the condition as a constraint (ADR 0006) |
| 24 | Last known position | An ordinary shared topic, since the Core knows no positions. A value past its age still reads as unset, unless the binding asks for the last known one. Then it comes with its age |
| 25 | Branching on a peer | `PeerReachable`, a condition in `plugins/standard`, with a setting for "heard directly" |
| 26 | Two peers share one key | **D** A binding reads the newest, or that of the one peer it names. A collection port reads all (ADR 0002 Q3) |

Going to a peer is `MoveToWaypoint` with its target bound to that peer's last known position. Robots
share geographic positions and behaviors steer by local ones, so the marine domain needs one node
that converts. `Rendezvous` is a saved subtree that ships with Poseidon:
go to an agreed point or to where a peer was last, and loiter until the peer is heard directly.

## The frame

One header for every link and every step of the build. It is a contract between Cores and is
versioned like Triton. These are the planned bytes of a 32-byte frame:

| Part | Contact | Start | Beacon |
| --- | --- | --- | --- |
| Version and kind, sender, who carries it on | 3 | 3 | 3 |
| Source, run, sequence | 4 | | 4 |
| Operator, target, first 4 bytes of the request ID | | 6 | |
| Hops left, age, topic or operation | 3 | 3 | 2 |
| Content | 20: ID 4, position 8, course 4, speed 4 | 20: mission hash 8, 12 for arguments | 5: state, holder, check of the ID. 2 for who it hears, one bit each. Half a byte for each cost: all 15 others fit |
| Total | 30 | 32 | 24 |

- **D** A slow link carries at most 16 robots, with the numbers 1 to 16.
- A robot has a number from 1 to 254, set in its platform file, and an operator has one in the authority file. A beacon carries a check of the robot's full ID, so two robots with one number are noticed. Commands to that number are then refused.
- What does not fit is split over several frames.

## What sound costs

At 100 bit/s and 1 km a turn is about 3.2 s: 2.6 s to send and 0.7 s to travel.

| Robots in turn | Heard every | Link counts as lost after | Own frames per minute |
| --- | --- | --- | --- |
| 3 | 10 s | 29 s | 6 |
| 10 | 32 s | 97 s | 2 |

- One frame in four is kept for beacons, a robot's own and those it passes on. A turn with nothing to say sends one too. Topics cannot starve them.
- With ten robots that is one beacon frame every two minutes each, and more where there is room to spare.
- What a robot reads is sent at the first meeting and when it changes, not in every beacon.

## What else it costs

- Forge gains a third contract, and the Core gains routing. Neither is seen in `TickContext`.
- A robot in the middle spends link time on others' values. Their worth is the only limit.

## What was measured

A prototype of the mesh in a network model, and the whole team with a real engine in each vehicle,
in one process on a simulated clock. Loss was random, frames were counted and not encoded, and no
Zenoh or separate Cores took part. Fresh: at most 60 s old, plus 3 s for each robot.

| Question | Chosen | Others |
| --- | --- | --- |
| Fresh values, ten robots in 1.6 km | the same graph on every Core: 85% | holding a route until one is 20% better 80%, distances only as in Babel 80%, everything to everyone 47% |
| Two scouts take each other for the way, in an hour | the same steps for all: 6 s | own cost exact, others' rounded: 817 s, in an early version |
| Overloaded link, age of a contact and of a position | worth per byte: 22 s and 61 s | strict priority 18 s and never sent, first come 52 s and 52 s |
| Fresh values, six robots in 1.6 km | one named carrier: 89% | anyone passes it on 71% |
| Values that a robot takes from one group to another | copies are kept: 100% arrive | not kept 0% |
| Median time to tag a target | 28.5 min | a perfect network 27.4 min |
| Missions that tag it within 90 min | the UUV returns to a scout when it hears nobody: 100% | it waits: 85% |

## Instead of

| Alternative | Why not |
| --- | --- |
| A link program beside each Core | A second process to run and watch, with a plugin system of its own |
| A transport inside Zenoh | Zenoh's transports are compiled in, so it means a fork. By default it sends a keep-alive every 2.5 s, about what one 32-byte frame takes at 100 bit/s |
| Every link at once, for everything | About half the fresh values with ten robots |
| Distances only, as in Babel | No loops seen, but larger beacons, and an operator cannot see the path |
| Strict priority | Under load the lower topics are never sent |
| Forwarding left to each modem's network | A value cannot cross from RF to sound |

## Revisit when

- A slow link needs more than 16 robots: send what changed, or route by distance alone.
- Robots in the middle may not be trusted with what they carry (#54).
