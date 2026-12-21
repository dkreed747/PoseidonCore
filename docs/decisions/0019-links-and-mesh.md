# ADR 0019: Links are plugins, and the Core is the mesh

Dec 21, 2026 · @Devon Reed · status: proposed. Calls marked **D** were made by Devon in the design session, the rest are defaults for Devon to confirm

Replaces ADR 0002 Q5 ("never forwards") and "the link layer picks bearers". The rest of ADR 0002
stands: trees see capacity and never the bearer, topics carry state, demand is per loaded mission.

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
  tree["Trees"] <-->|"ports: values with source and age"| team["core_team<br/>peers, readers, priority, routes"]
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
| 3 | Capacity | The link reports its largest frame, bits per second and delay. The Core measures loss, and when it last heard each peer on it |
| 4 | Who decides when to speak | The link. It asks the Core for the next frame when its turn comes, so taking turns stays with the modem and the newest value goes |
| 5 | Too small for everything | The topic's priority first, then what has waited longest. A newer value replaces one that waits. An expired one goes last |
| 6 | Zenoh | The one built-in link. Clients keep using it. A value passed on to it is published under its source's key |

## Mesh

| # | Call | Decision |
| --- | --- | --- |
| 7 | Which link a value takes | **D** The best one, never several at once: the earliest expected arrival. Between two links to one neighbour, what already waits on each counts too |
| 8 | Who passes a value on | **D** The Core, below the tree. Only the Core holds both the RF and the sound link |
| 9 | Beacons | Each lists who its sender hears and what each link costs: delay, plus size over speed, times the tries that loss takes. Beacons are passed on, so every Core holds the same graph |
| 10 | Routes | The shortest path on that graph. It is one function, from graph and destination to the next neighbour, so a better method can replace it |
| 11 | Flapping | A link's cost is smoothed where it is measured, before it goes in the beacon. A Core never holds on to an old route by itself: two that did could send a value back and forth for good |
| 12 | One carrier | A frame names the neighbour that must carry it on. Whoever hears it may use it, nobody else passes it on. So two scouts do not both send one contact to the UUV |
| 13 | A lost link | Nothing heard for three of the peer's turns. Anything heard is a sign of life |
| 14 | No path | The Core keeps the newest copy of each value that a peer it knows of reads, and hands it on when it meets that peer, or one with a path to it. The number of copies is capped |
| 15 | Expiry | Decides what a plain binding reads and what is sent last, not what is kept. Replaces ADR 0002's rule for store-and-forward |
| 16 | Newest | By sequence number within one run of the source, by age between two runs, so a robot that restarts is not ignored. A copy already seen is dropped, and hops are limited |
| 17 | Age | A frame carries the value's age. Each hop adds its own wait and the link's delay, so no clocks need to agree |
| 18 | A modem with a mesh of its own | A link that reaches more peers directly |

## Peers in a mission

| # | Call | Decision |
| --- | --- | --- |
| 19 | What an author sees | **D** Peers are data that missions build on |
| 20 | How | The key `team.peers`, a list of `team.Peer`: ID, name, kind, last heard, heard directly or through others, capacity of the path, mission state, who holds control |
| 21 | Out of range | **D** Normal. A peer that goes silent stays in the list with its age. It raises no fault and fails no mission. An author who wants that marks the condition as a constraint (ADR 0006) |
| 22 | Last known position | An ordinary shared topic, since the Core knows no positions. A value past its age still reads as unset, unless the binding asks for the last known one. Then it comes with its age |
| 23 | Branching on a peer | `PeerReachable`, a condition in `plugins/standard`, with a setting for "heard directly" |

Going to a peer is `MoveToWaypoint` with its target bound to that peer's last known position. Robots
share geographic positions and behaviors steer by local ones, so the marine domain needs one node
that converts. A rendezvous is a saved subtree: go to the agreed point, loiter until the peer is
heard directly.

## The frame

One header for every link and every step of the build. It is a contract between Cores and is
versioned like Triton. These are the planned bytes of a 32-byte frame:

| Part | Contact | Start | Beacon |
| --- | --- | --- | --- |
| Version and kind, sender, who carries it on | 3 | 3 | 3 |
| Source, run, sequence | 4 | | 4 |
| Operator, target, first 4 bytes of the request ID | | 6 | |
| Hops left, age, topic or operation | 3 | 3 | 2 |
| Content | 20: ID 4, position 8, course 4, speed 4 | 20: mission hash 8, 12 for arguments | 5: state, holder, check of the ID. Then 3 per neighbour: 6 fit |
| Total | 30 | 32 | 32 |

- A robot has a number from 1 to 254, set in its platform file, and an operator has one in the authority file. A beacon carries a check of the robot's full ID, so two robots with one number are noticed. Commands to that number are then refused.
- What does not fit is split over several frames.

## What sound costs

At 100 bit/s and 1 km a turn is about 3.2 s: 2.6 s to send and 0.7 s to travel.

| Robots in turn | Heard every | Link counts as lost after | Own frames per minute |
| --- | --- | --- | --- |
| 3 | 10 s | 29 s | 6 |
| 10 | 32 s | 97 s | 2 |

- One frame in four is kept for beacons, a robot's own and those it passes on. A turn with nothing to say sends one too. High priority topics cannot starve them.
- With ten robots that is one beacon frame every two minutes each. It works for slow missions and no more.
- What a robot reads is sent at the first meeting and when it changes, not in every beacon.

## What else it costs

- Forge gains a third contract, and the Core gains routing. Neither is seen in `TickContext`.
- A robot in the middle spends link time on others' values. Priority is the only limit.

## Instead of

| Alternative | Why not |
| --- | --- |
| A link program beside each Core | A second process to run and watch, with a plugin system of its own |
| A transport inside Zenoh | Zenoh's transports are compiled in, so it means a fork. By default it sends a keep-alive every 2.5 s, about what one 32-byte frame takes at 100 bit/s |
| Every link at once | Uses up the slow link, which all robots in range share |
| Forwarding left to each modem's network | A value cannot cross from RF to sound |

## Revisit when

- Teams on sound grow past about ten: send what changed, or route by distance alone.
- Robots in the middle may not be trusted with what they carry (#54).
