# ADR 0019: Links are plugins, and the Core is the mesh

Dec 21, 2026 · @Devon Reed · status: proposed. Calls marked **D** were made by Devon in the design session, the rest are defaults for Devon to confirm

Replaces ADR 0002 Q5 ("never forwards") and "the link layer picks bearers". The rest of ADR 0002
stands: trees see capacity and never the bearer, topics carry state, demand is per loaded mission.

At best every robot reaches every other directly and fast. From there it degrades step by step,
and a robot on its own is a normal state, not a fault.

```mermaid
flowchart LR
  gs["Ground station"] <-->|RF| s2["Scout 2"]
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

## Links

| # | Call | Decision |
| --- | --- | --- |
| 1 | What a link is | **D** A new plugin kind in Forge, beside nodes and `Io`. It moves frames of bytes and reports its capacity. It knows no topic, type or route |
| 2 | How many | **D** Any number per robot, each a named entry in the platform file. The name appears in logs, never in a key, a port or a mission |
| 3 | Capacity | The link reports its largest frame, bits per second and delay. The Core measures loss, and when it last heard each peer on it |
| 4 | Who decides when to speak | The link. It asks the Core for the next frame when its turn comes, so taking turns stays with the modem and the newest value goes |
| 5 | Too small for everything | The topic's priority first, then what has waited longest. A newer value replaces one that waits. An expired one is dropped |
| 6 | Zenoh | The one built-in link. Clients keep using it. A value passed on to it is published under its source's key |

## Mesh

| # | Call | Decision |
| --- | --- | --- |
| 7 | Which link a value takes | **D** The best one, never several at once. Best is the earliest expected arrival: delay, plus what already waits, plus size over speed, times the tries that loss costs |
| 8 | Who passes a value on | **D** The Core, below the tree. Only the Core holds both the RF and the sound link |
| 9 | Routes | A beacon lists who its sender hears and at what cost. Each Core works out the best path from those, with the measure of row 7. It is one function (graph and destination in, next neighbour out), so a better method can replace it |
| 10 | Flapping | A route changes at once when its link is lost, and otherwise only for one at least 20% better |
| 11 | A lost link | Nothing heard for three of the peer's intervals on that link. A slow link is not lost sooner than its speed allows |
| 12 | No path | The Core keeps the newest copy of each value that a peer it knows of reads, and hands it on when it meets that peer, or one with a path to it. So a scout that sails between two groups carries news. The age says how old it is, and the number of copies is capped |
| 13 | Loops and copies | Each value has its source, a sequence number and the hops it has left. The newest wins, a copy already seen is dropped |
| 14 | Age | A frame carries the value's age. Each hop adds its own wait and the link's delay, so no clocks need to agree |
| 15 | A modem with a mesh of its own | A link that reaches more peers directly |

## Peers in a mission

| # | Call | Decision |
| --- | --- | --- |
| 16 | What an author sees | **D** Peers are data that missions build on. The key `team.peers` is a list of `team.Peer`: ID, name, kind, last heard, reachable, capacity of the path, mission state, who holds control |
| 17 | Out of range | **D** Normal. A peer that goes silent stays in the list with its age. It raises no fault and fails no mission. An author who wants that marks the condition as a constraint (ADR 0006) |
| 18 | Last known position | An ordinary shared topic, since the Core knows no positions. A value past its age still reads as unset, unless the binding asks for the last known one. Then it comes with its age |
| 19 | Branching on a peer | Two nodes in `plugins/standard`: `PeerReachable`, a condition, and `PeerValue`, which puts one peer's last value of a topic in a key |

Going to a peer is then `PeerValue` and `MoveToWaypoint`. A rendezvous is a saved subtree: go to
the agreed point, loiter until `PeerReachable`. Neither needs a new behavior.

## What it costs

- Forge gains a third contract, and the Core gains routing. Neither is seen in `TickContext`.
- The frame format is a contract between Cores and is versioned like Triton. A contact, a start and a stop must each fit in one 32-byte frame, and a test holds that.
- A robot in the middle spends link time on others' values. Priority is the only limit.
- Beacons grow with the number of neighbours. Three to ten robots fit on sound, a swarm does not.

## Instead of

| Alternative | Why not |
| --- | --- |
| A link program beside each Core | A second process to run and watch, with a plugin system of its own |
| A transport inside Zenoh | Zenoh's transports are compiled in, so it means a fork. By default it sends a keep-alive every 2.5 s, about what one 32-byte frame takes at 100 bit/s |
| Every link at once | Uses up the slow link, which all robots in range share |
| Forwarding left to each modem's network | A value cannot cross from RF to sound |

## Revisit when

- Beacons fill the slow link: send what changed, or route by distance alone.
- Robots in the middle may not be trusted with what they carry (#54).
