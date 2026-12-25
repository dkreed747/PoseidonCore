# ADR 0019: Links are plugins, and the Core is the mesh

Dec 21, 2026 · @Devon Reed · status: proposed. Rows marked **D** are calls by Devon, in the design session or in his review of the prototype. The rest are defaults

Replaces ADR 0002 Q5 ("never forwards"), "the link layer picks bearers" and "unsubscribed topics are not
sent" (row 20). The rest of ADR 0002 stands: trees see capacity and never the bearer, topics carry state, demand is per loaded mission.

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
  team <-->|bytes| z["Link plugin: Zenoh"]
```

A ground station takes part in the mesh with its own links and has no engine: Poseidon C2, ADR 0022.
At first it was to be a Zenoh client, or a Core without a mission where it has only a modem. Until
it has its links, it reaches each Core over Zenoh, as any client.

## Links

| # | Call | Decision |
| --- | --- | --- |
| 1 | What a link is | **D** A new plugin kind in Forge, beside nodes and `Io`. It moves frames of bytes and reports its capacity. It knows no topic, type or route |
| 2 | How many | **D** Any number per robot, each a named entry in the platform file. The name appears in logs, never in a key, a port or a mission |
| 3 | Capacity | The link reports its largest frame, the time between its turns and the time on the way. The Core measures loss from the counter in each frame, as a running average that takes one tenth from each new frame. A frame that comes late takes back that it was missed: two that keep swapping places read as a loss of one half before. Of each robot it hears 20 frames in a second and 4 more for each turn in it, so that no peer holds up the tick, which waits for the same lock |
| 4 | Who decides when to speak | The link, as in the sketch below. So taking turns stays with the modem, and the newest value goes |
| 5 | Too small for everything | **D** What is worth most for each byte goes first: the weight of the topic, times how much newer the reader's copy gets against the max age, times the chance to arrive, over the bytes. A newer value replaces one that waits. An expired one goes later |
| 6 | Zenoh | A link plugin like any other, `plugins/zenoh` (#444), with a session of its own. Clients keep the API's, which is built in. Before, Zenoh was to be the one built-in link, with a value published under its source's key: that is a second way for values to cross, beside the frame, and only a fast network would have had it. See "Zenoh as a link" |

A link is made from its entry in the platform file, as an `Io` is, and gets a `Mesh` where an `Io`
gets an `Ingest`. The sketch as built, with its promises, is `libs/forge/include/poseidon/link.hpp`:

```cpp
struct Capacity {
  std::size_t frame;  // the largest frame, bytes
  double turn_s;      // the longest time between two of its frames. Without turns: how often it asks
  double air_s;       // from the start of sending to the last byte heard
};
class Mesh {  // the Core's side. Both calls: from any thread of the link, never waiting for a tick
 public:
  virtual std::vector<std::byte> next_frame() = 0;            // my turn: what do I send? Empty: nothing
  virtual void hear(std::span<const std::byte> frame) = 0;  // whole frames only: drop damaged ones
};
class Link {
 public:
  virtual Capacity capacity() const = 0;  // may change while it runs, and is called from any thread
};
```

- Every frame is for all who can hear it. A radio that talks to one robot at a time sends it to each, or is one link for each robot.
- A link without turns asks at a steady pace, such as twice a second. Zenoh does so too.

### Zenoh as a link

| Tried | Seen | So |
| --- | --- | --- |
| 1400 bytes twice a second over TCP, on a network that takes 1000 byte/s | Nothing is lost. Frames wait in the network's buffers, and after 35 s one arrives 24 s late. The Core would have taken it for 10 ms old | Each frame has its sender's clock beside it. What it took longer than the fastest one from that sender is the link's time on the way (row 17), so its age is right to within the network's least delay. No clocks need to agree. Two clocks drift apart by up to 1 in 10,000 each, so the fastest time is let grow by 2 in 10,000. A sender not heard for 60 s, or four of its turns, is forgotten, since each start of a robot is a new sender, and 254 are kept: more made up by an outsider cost a Core 29% of a processor. The clock is the one that goes on while a machine sleeps |
| The same network silent for 5 s | All 10 frames come at once, the oldest first | The same. The last is the newest |
| One robot speaks each 0.5 s, another each 5 s | The first lost the second six times in 32 s | A frame also says how often its robot speaks, and the link's turn is the longest it hears. That is 60 s at the most: with an hour, one robot, or one frame of an outsider, hid every loss for hours. It is 0.05 s at the least, as the Core reads 20 frames a second (row 3) |
| An outsider sends frames without a clock that can be read | Zenoh logged each one: 107 MB in 5 s | The size is checked before Zenoh reads it |
| A port that is taken, or an address the machine does not have yet | Zenoh logs an error at each try, once a second for as long as it lasts | The pause between two tries doubles, up to 30 s |
| Robots 2 and 3 connect to robot 1 only | They do not hear each other. If one of them listens, Zenoh tells the other of it and they connect | No setting: the mesh passes values on (#190) |
| One robot that takes a connection and never answers | The others are heard. The end of the Core waited for it, 6.5 s | A connection is given up after 2 s |
| A name in a `udp/` endpoint that cannot be looked up | The whole link stayed closed, to the other robots too | `udp/` takes an address only |

## Mesh

| # | Call | Decision |
| --- | --- | --- |
| 7 | Which link it takes | **D** The best one: the earliest expected arrival. A command that may come too late that way takes every link and path (ADR 0020 row 17). A value never does, since a newer one follows |
| 8 | Who passes a value on | **D** The Core, below the tree. Only the Core holds both the RF and the sound link |
| 9 | Beacons | **D** Each carries its sender's ID and mission state, who it hears and what each link costs: half the wait for a turn plus the time on the way, over the share of frames that arrive. The robot that hears measures it, for its best link to that neighbour. Each direction counts on its own (rows 29, 30 and 34). It is new when what it says changes, and after a second at the latest. It is passed on, each once, on the link where a robot that does not hear the one it came from hears this one, so every Core whose words reach another holds the same graph |
| 10 | Routes | The shortest path on that graph. It is one function, from graph and destination to the next neighbour, so a better method can replace it |
| 11 | Flapping | A cost is one of 16 steps: 0.2 s, and each 1.8 times the last. It moves to the nearest step when the measure is off by more than three quarters of a step, a factor of 1.55. The time on the way is averaged like the loss, a tenth from each new frame, so that single late frames do not move it. Its own Core plans with the same step as everybody else. No Core holds on to an old route by itself: two that did could send a value back and forth |
| 12 | One carrier | A frame names the neighbour that must carry it on. Whoever hears it may use it, nobody else passes it on. So two scouts do not both send one contact to the UUV |
| 13 | A lost link | Nothing heard for three of the peer's turns, and at least 3 s, as a busy machine may hold up a fast link. A link that loses frames gets more turns: as many as its measured loss leaves empty once in 100,000 times, so 5 at one in ten, 8 at one in four, 17 at one half and 34 at the most, as the average gets no higher than 71% (#494). Before it was three for all, and by sound with half of the frames lost a robot two hops away was out of reach half of the time. Anything heard is a sign of life. Its loss is kept, and a gap counts for three missed frames at most, so a robot that was away for an hour looks good again after about 90 s by sound, and one that starts again within 3 s has a loss of 24% at first. With 20 for a gap that was 79%. A link that really loses 70% measures 56% so, which keeps the order right. Forgetting the loss was tried: by sound three misses in a row are common, each wiped the evidence, and a link that loses 70% measured 10% |
| 14 | No path | **D** The Core keeps the newest copy of each value that a peer it knows of reads, and hands it on when it meets that peer, or one with a path to it. Copies use only room that nothing else wants, and their number is capped |
| 15 | Expiry | **D** Decides what a plain binding reads and what is sent later, not what is kept. Replaces ADR 0002's rule for store-and-forward |
| 16 | Newest | By age where that is clear. Where the rounding of the ages leaves a doubt, by sequence number within one run of the source, and between two runs the newer run, whose number is in the frame. So neither a robot that restarts nor one whose numbers turned over while it was away is ignored. A copy already seen is dropped, and hops are limited. See "The frame" |
| 17 | Age | A frame carries the value's age. Each hop adds its own wait and the link's delay, so no clocks need to agree |
| 18 | A modem with a mesh of its own | Needs nothing special: it is a link that reaches more peers directly |
| 19 | Lost frames | A value is sent again at growing intervals until a newer one replaces it, on fast links too |
| 20 | What travels | A topic marked as shared. First what a tree reads that runs on a robot in reach, a mission or its fallback, and the rest in room that is left (#51). Replaces **D** "while a tree that runs somewhere reads it": see "What it took to send first what is read" |
| 21 | Where a topic is declared | Where its key is: in a plugin's `Key`, or in the mission's `blackboard`. `shared` takes the max age on the other robots (#536), and the weight with #171. At first the max age was to be the key's own: see "What the first slice taught". So a plugin's author and a mission's author can both share |
| 22 | Its number | Each robot numbers its own topics, and tells for each: a 4-byte hash of the name, a 2-byte hash of the type with its fields, weight and max age. Nobody hands out numbers. A robot marks in its own list the keys that its tree reads (#51), and not in a list of two hashes for each, as first planned. If only the type differs the value is not read, and both Cores log it |

### One-way links and silent robots

Decided after a second prototype. All are built but row 33 (#470, #471, #472), which waits for commands that cross links (#191). How row 31 is built: see "What silence taught".

| # | Call | Decision |
| --- | --- | --- |
| 29 | A direction of a link | **D** Counts on its own: it costs what its hearer says, and that nothing comes back over it is fine. Before, both directions cost what the worse end said, and there was no edge unless each had said that it hears the other (#471) |
| 30 | Whose word counts | That of every robot whose words can still get here, by any way. So a robot that dies is noticed as in row 13, and row 35 brings a newer word of the others, so no new time limit is needed. One exception: when a robot no longer hears another by a link, what that one said before of hearing it there is in doubt. The rest of the team sees it by a beacon that no longer names the other, or names it by a link that costs more. Until a newer word, both directions cost what the first one says, as in the two-way rule, and a direction for which it says nothing is the last resort. A word is newer when it was written later than the loss by four times what the link cost, as the other may notice it a little later, and for the robot that lost the link itself by 20 times what the other says it costs, while that one still names this link and misses more on it, as it then gets more turns (row 13). Beacons that are passed on go by the same answer. So a link that breaks both ways is noticed as in row 13, and no byte of the frame moves (#471, #494) |
| 31 | A silent robot | **D** Its mission asks for it with a node, for all links to the team and for some time at most. It says so in a last beacon. The others then send to it by that word, which is not in doubt as in row 30, and nothing through it. Silence ends with the mission, so a fallback tree speaks unless it asks for silence too (#472). They go on sending it what it last said that it reads (#51) |
| 32 | How a link learns of it | `next_frame` gives no bytes, and the link sends nothing. That keeps the Core quiet and not the hardware: a modem may answer pings, and a network acknowledges. **D** True radio silence is the platform's job |
| 33 | A command to a silent robot | **D** Is sent, and shown as "Sent, not confirmed: the robot is silent". A stop thins out to one turn in eight, as in ADR 0020 row 23 (#191) |
| 34 | Which link | A frame says on which of its sender's links it is, by the place of its name in the alphabet: 0, 1, 2, and 3 for all the others. A beacon says for each neighbour on which of its links it was heard, the cheapest. So a sender knows the link that works, and one numbered 3 uses all that share the number |
| 35 | Beacons that nobody here is known to need | Are passed on too, over every link: in room that is left, and first in one frame of 16. So a ring of one-way links finds itself, and what a robot says no longer counts for good where it was the last word to arrive. Before, this was only for a robot to which no way was known |
| 36 | A beacon that says something new | Goes first in one frame of four, beside the one of four in which beacons lead in turn. So values lead in half of the frames at the least, and in three of four when nothing is new. An agent's default, in `defaults.md` |

| Tried | Seen | So |
| --- | --- | --- |
| Six in ten links work one way, 150 random teams | The two-way rule finds 77% of the ways there are, at 1.8 times the cost. Each direction on its own finds all, at the best cost. Neither has loops | Row 29 |
| Pass beacons on only over links where somebody is known to listen | A ring of one-way links never finds itself: each waits to be told who hears it | Whoever hears words and knows no way back passes beacons on everywhere, in room that is left |
| A robot goes silent without a word, and only it reads a value | Nobody sends it any more: 0% fresh. With a last word 62%, and 87% while it speaks | Row 31 |
| A stop to a silent robot, repeated each turn | It takes 34% of a sound link for good, and other values are 890 s old. Thinned out 6%, and 15 s | Row 33 |

## Peers in a mission

| # | Call | Decision |
| --- | --- | --- |
| 23 | What an author sees | **D** Peers are data that missions build on |
| 24 | How | The key `team.peers`, a list of `team.Peer`: ID, name, role (ADR 0021), last heard, heard directly or through others, the path, mission state, who holds control. The path has `latency_s`, one way, and `throughput`, bytes/s of its slowest hop. Loss is counted in both. Built so far: see "What a mission reads of its team" |
| 25 | Out of range | **D** Normal. A peer that goes silent stays in the list with its age. It raises no fault and fails no mission. What the robot then does is up to the mission's author: some robots do not care about peers, a swarm may work to keep them. An author who wants a silent peer to fail the mission asks for it in a condition (ADR 0006) |
| 26 | Last known position | An ordinary shared topic, since the Core knows no positions. A value past its age still reads as unset, unless the binding asks for the last known one. Then it comes with its age |
| 27 | Branching on a peer | `PeerReachable`, a condition in `plugins/standard`: a peer by name or by role (ADR 0021), with a setting for "heard directly" |
| 28 | Two peers share one key | **D** A binding reads the newest, that of the one peer it names, or the newest from a role (ADR 0021 row 7). A collection port reads the latest of every peer, each with its role (ADR 0002 Q3) |

Going to a peer is `GlobalMoveToWaypoint` with its target bound to that peer's last known position,
as robots share geographic positions (ADR 0016, row 6c). `Rendezvous` is a saved subtree that ships with Poseidon:
go to an agreed point or to where a peer was last, and loiter until the peer is heard directly.

## The frame

One layout for every link and every step of the build. It is a contract between Cores and is
versioned like Triton. A frame starts with 3 bytes: version and link, sender, and a counter that goes up by
one with each frame of that link. Then come the items, as many as fit. This is version 5: version 1
had no links, version 2 no last word, version 3 did not say what a robot reads, and version 4 had 8 bytes for
every number. The bytes, bit by bit, are at the top of `libs/core_team/include/poseidon/core/team/frame.hpp`:

| Bytes of an item | Value | Command | Reply |
| --- | --- | --- | --- |
| Kind and hops left, who carries it on, age | 3 | 3 | 3 |
| Whose it is | 5: source, run, sequence 2, topic | 7: operator, target, request ID 4, operation | 7: robot, operator, request ID 4, result |
| How long it is of use, coded as the age is | | 1, and 0 for a stop: no end | |
| Content of a contact, a start | 20 at the most: ID 1 to 5, position 8 or 9, course 3, speed 3 | 18: mission hash 8, arguments 10 | |
| With the 3 of the frame | 31 | 32 | 13 |

- **Length.** One bit of the kind marks the last item. Any other has its length in the byte after its kind, so a reader knows from the first byte which it is. That length is 255 at most: a longer item goes last, or in parts.
- **Age.** One byte, up to a day: 255 × ln(1 + s) / ln(86401). A step is 4.6% of the age, rounded to the nearest, so 60 s is good to about 1.4 s. Each hop rounds again and adds as much.
- **How long of use.** 0 is without end. Any limit, however short or already past, is at least 1, so a command that is too late never becomes one that lasts.
- **Too large.** An item is split. Each part repeats all but the content and adds 4: its number and how many there are. All but the last hold the same, so parts cut for two links fit together if there are as many. A robot joins the parts before it passes the item on, and drops them if some never come. It takes 256 parts and 64 KiB at the most: see "What it took to send a name in parts".
- **Hops.** How many links an item may still cross, with the one it is sent on: 8 from its source, and one less from each robot that passes it on.
- **Run.** The count of the Core's starts, kept in the state folder (#469, ADR 0014 row 17b). So a Core with links and no `state` folder does not start (**D**, Dec 22): a run number from the clock is wrong on a robot without one. If the folder is wiped the count begins again, and for about a second, longer over slow links, a new value can lose a doubt to an old one. The same holds where a disk never took the last count, as two starts then have one number.
- **Topics of a run.** The numbers of a robot's topics are those of one run, so a value is read only by the list of topics from its own run. One that comes before that list is dropped. The last value from before the start stays, with its age, for as long as its robot shares the key. Only where a list of the same run gives other numbers does every value go: that is a start whose count no disk took, and one of them may have been read as another key.
- **Sequence.** Each topic has its own. It counts the values of the topic that the robot sends, not those it writes, so it turns over late.
- **Newest.** Two ages are clear when they are further apart than both may be off: 2.3% for each link crossed, plus half a second. When both are a day or more, all that a byte can say, the numbers decide.

The Core's own data are values too, with fixed topic numbers, so they are repeated, passed on and
replaced like any other:

| Topic | Content |
| --- | --- |
| 0, the beacon | Mission state 1 (0 not said, 1 idle, 2 a mission runs, 3 its fallback tree flies), holder 1, a check of the full ID 3, who it hears 2, half a byte for each cost, and two bits for each link if one is not 0: 15 at the most, 26 bytes with all headers, and 30 with links. One more for a last word: how long the robot is silent at most. A robot numbered above 16 is added with 2 bytes, number and cost, and a frame that has one is split if it must be |
| 1 | Free. It was to be what the robot reads: see "What it took to send first what is read" |
| 2, who it is | Full ID 16, a check of its authority file 4, the length of its name 1, the name, and the role to the end. The name has 1 to 64 bytes and the role up to 64, with no control character |
| 3, its topics | 9 bytes each: number 1, hash of the name 4, hash of the type 2, weight 1 with 0x80 set if a tree of this robot reads the key of others, max age 1, coded as the time that a command is of use. A number is there once |
| 4 to 255 | Its shared topics |

- **D** A slow link carries at most 16 robots, with the numbers 1 to 16.
- A robot has a number from 1 to 254, set in its platform file, and 0 stands for nobody. Two robots with one number are noticed by the check of the ID. Such a number then takes a stop, which both obey, and no other command. Who has heard both of them reads no value of that number until it starts again.
- An operator has a number from 1 to 254 in the authority file, the same in every robot's. 0 is one that is not listed, who can still stop. As the holder in a beacon, 0 is nobody.
- The check of the authority file is the FNV-1a hash of a line `<number> <name> <role>` for each who has a number, in the order of the numbers and each with a line break after it. The role is 0 for an observer, 1 for an operator and 2 for a supervisor. A check of 0 is a robot without such a file, and a hash of 0 is sent as 1.

The content of a shared topic is its value, in the order of its type and big-endian:

| Type | Bytes |
| --- | --- |
| bool | 1: 0 or 1 |
| int | 1 to 10, as Protobuf writes a `sint64`: the nearer to 0, the shorter. 1 to 63, 2 to 8191, 4 to 134 million |
| float | 8 |
| float in a field that has decimals | The number times ten to their power, rounded: 1 added to the code of that int, written as Protobuf's `uint64`. One of 2^53 or more, or that is not a number, is a 0 and then the 8 bytes of the float |
| time, duration | 8. A time is nanoseconds since 1970, a duration nanoseconds |
| string | Length 4, then its bytes |
| id | 16 |
| optional | 1: 0, or 1 and then the value |
| list | How many 4, then each |
| struct | Its fields, without their names |
| enum | The place of its symbol 2, from 0 |

The hash of a name is FNV-1a with 32 bits. That of a type is Forge's `type_hash`, its four parts of 16
bits combined by exclusive or. So a field that is renamed, added, moved or given another default or other
decimals makes another type, and so do an enum's symbols in another order. A narrower integer does not: a number that
is too large for it is no value there.

A number is as exact as on its own robot, unless its field says how many decimals the others get: see "What
shorter numbers took".

## What sound costs

At 100 bit/s and 1 km a turn is about 3.2 s: 2.6 s to send and 0.7 s to travel.

| Robots in turn | Heard every | Link counts as lost after | Own frames per minute |
| --- | --- | --- | --- |
| 3 | 10 s | 29 s | 6 |
| 10 | 32 s | 97 s | 2 |

- One frame in four is kept for beacons, a robot's own and those it passes on. A turn with nothing to say sends one too. Topics cannot starve them. One with news goes first in another one of four (row 36).
- With ten robots that is one beacon frame every two minutes each, and more where there is room to spare.
- Topics 2 and 3 take turns with the values after a meeting and when they change, five times each. After that they go last, as keys that nobody reads.
- A beacon that fits in no frame of a link, as it has robots above 16, goes in parts.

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
| Which of two copies is newer, 200,000 pairs up to a day old and 8 hops, of a topic sent at most once a second (measured in the build, `Newest` in `frame_test.cpp`) | row 16: none wrong | by age alone 4% wrong, by sequence number alone 13% |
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

## What the first slice taught

Two Cores, one link and one key read by role (#384), before the graph and the routes:

| Tried | Seen | So |
| --- | --- | --- |
| Each frame has all that is in force, again and again | One link needs no list of what was sent, no repeats and no sign of a lost link: age ends a value. One class of 200 lines | The map (#50) starts when there is a second way to a robot |
| A peer's value through the same inbox as an Io's | The inbox has one place for a key, the sender does not know the reader's mission, and a mission that starts later has missed the value | The tick asks for what its tree reads, by role. All robots' values are kept, so a port that takes every one (#49) asks the same way |
| What comes in last is the newest | With a fast and a slow link, the slow one's late copy brought back an old value, and a role its robot had dropped | One place asks row 16 before it takes a value, a name or a list of topics |
| A behavior's required port, bound to a peer | The first lost frame was a fault and ended the mission, against row 25 | The node fails without a fault, and a `Fallback` decides |
| The key's own max age, for a peer too | `nav.geo_position` is good for 1 s, as its own vehicle steers by it. With a frame every 0.5 s, two lost in a row end it. By sound, every 10 s, it never lasts to be read | `shared` takes an age of its own (#536), without a default, as the key's own is the wrong one on any slow link. `nav.geo_position` has 60 s, six turns of three robots by sound |
| Numbers as they are, 8 bytes each | A position takes 16 bytes, not the 8 of the table above. A robot's name takes 40, which is more than a frame by sound has | A field says how many decimals others get (#538), and names go in parts: see "What it took to send a name in parts" |

## What the graph taught

Step 2 of the map (#50, #442), with teams on a simulated clock (`graph_test.cpp`):

| Tried | Seen | So |
| --- | --- | --- |
| Where two ends of an edge differ, the newer beacon is right (row 9 before, and the prototype) | Where only one hears the other, there is an edge after each beacon of the one and none after each of the other: 1072 changes of a way in 10 minutes. With 70% loss one way, 3876 in 30 minutes | The worse end is right, and an end that hears nothing is the worst: 0 and 36 changes |
| Each direction costs what its hearer says | It is as calm, with 0 and 18 changes, and a link that works one way stays of use | Not taken, as a robot cannot tell by itself that such a link delivers: nothing comes back over it, while a stop waits to be confirmed (ADR 0020). It is the one to try if one-way links turn out to be common. Taken after all in row 29: the sender learns of it by any other way back, and a stop that nobody can confirm thins out (row 33) |
| Two links that each work one way, opposite ways | There is an edge, but beacons are passed on over the link where the other is deaf. The robots behind stay unknown to it | A beacon says over which link its sender hears (row 34, #443) |
| Pass a beacon on where somebody does not hear its source | Six robots on one radio, one of which also hears a seventh by sound: for each 10 beacons that this one passes on, the other five repeat them 50 times | Ask whether somebody has no edge to the robot it came from. Only the neighbour speaks |

Later, with one neighbour that speaks each 0.5 s and made-up times on the way (#449), as the Zenoh link says what each frame really took:

| Tried | Seen | So |
| --- | --- | --- |
| Take that time as it comes | One frame in twenty 0.1 to 0.6 s late: 82 changes of a step in 10 minutes. A network stuck for 1 s in every 10: 119. Two steps up, a direct way costs more than two good hops | Average its logarithm, of 1 and the time over 0.2 s: 0 and 2 changes. A network too slow for its frames costs more after 1.7 s in place of 0.9 s |
| Average the time itself | As calm with the rare late frames, but a single one 3 s late takes the cost two steps up, and the logarithm one | The logarithm |
| Average its logarithm as a share of the wait for a turn | An average made with one wait is multiplied by the next. With 3 s on the way all along, and a robot that speaks each 5 s there for 30 s of each minute: 57 changes in 10 minutes | A fixed share, the 0.2 s of the first step, and the wait is added to the average: 0 changes |
| Average the wait for a turn too | A robot that speaks each 5 s and is there for 30 s of each minute: 58 changes in 10 minutes, as each real one is walked in several steps | The wait is what the link states and no measure. It counts at once: 19 changes |

## What one-way links taught

Rows 29, 30, 34 and 35 as built (#471), with teams on a simulated clock (`graph_test.cpp`). Before is the two-way rule. By sound a frame has 32 bytes, and each robot has a value to send unless it says otherwise.

| Tried | Seen | So |
| --- | --- | --- |
| Random teams of 3 to 8 robots, 1 to 3 links each, six in ten of the working ones one-way, and two links that break later | Every Core finds the shortest way to every robot that can be reached and whose words arrive. No loops | Row 29 |
| Pass beacons on everywhere only while no way back is known | A robot whose transmitter had died kept its ways for good, and so did others that heard of it in a ring: each believed the last word it had | Row 35, always |
| Row 35, always | Nothing old stays. It takes one frame in 16 on a slow link, so six robots that all hear each other send 2028 values in place of 2100, and 126 bytes in place of 88 of a frame of 1400 with six robots. It is slow: a robot that hears one of two others learns after 110 s that its transmitter is dead, before 41 s, and one that hears one of seven after 39 minutes, before 100 s | Taken. One that hears the others itself learns it from their next beacons |
| Pass beacons on also to a robot that is heard and has not said that it hears this one | One that never hears made five others, on a slow link, pass on 1185 beacons in 1200 frames | It falls under row 35: 180, after the values, and their own beacons go out 1140 times in place of 450 |
| Sixteen robots meet for the first time by sound, one frame in five lost | On one link 1442 s, before 2870 s. In two groups with one robot in both 1646 s, before 1694 s. In two groups without any value 687 s, before 387 s: the links take two bytes, so a beacon no longer fits beside the empty list of topics | Left at first. Since names go in parts, the list goes last once it is known |
| A robot dies, two hops by sound | Known after 79 s on average, before 67 s. Without values 34 s, as before | Row 30 |
| Radio breaks both ways and sound is left. How long until the way goes by sound | Before 3 s, as each robot's own ears decided. Now it waits for a newer word of the other, by sound: 39 s where the two hear each other, 134 s through a third robot. Beacons that are passed on take the dead link first until then, and `latency_s` is wrong | Solved in #494: "What a link lost both ways taught" |
| What a robot said before it was no longer heard counts no more | Through a third robot 3 s again, a dive as slow as before. With 70% loss in one direction 334 changes of a way in 30 minutes, against 18 | Not taken as it was. Taken in #494 with changes |
| A beacon that says something new goes first in every second frame | With loss there is always news. Values led in 26% of the frames, before 75%, and a beacon that said nothing new could wait for good | Not taken |
| The same in one frame of four, with a turn of its own | No beacon waits longer than five frames beside four others. Values lead in 62% of the frames with one in five lost, and in half where a robot is in two groups. Sixteen robots meet after 659 s on one link and 807 s in two groups, or 549 s without values. A death over two hops is known after 45 s, a dive after 16 s, a break with the way left through a third robot after 70 s | Row 36 |

## What a link lost both ways taught

Row 30's exception and row 13's turns as built (#494), with teams on a simulated clock. A frame arrives after its time on the way. By sound a frame has 32 bytes and a turn is 9.6 s, and each robot has a value to send. Before is #471.

| How long the dead radio is still taken for the best way, 40 breaks, mean and worst | Two-way rule | Before | Now |
| --- | --- | --- | --- |
| A dive: both hear each other by sound | 3 s, 3 s | 23 s, 42 s | 3 s, 3 s |
| The way left goes through a third robot | 3 s, 3 s | 90 s, 118 s | 3 s, 3 s |
| The radio lost one frame in five before | 3 s, 3 s | 23 s, 42 s | 4 s, 7 s |
| It lost one in two | 3 s, 3 s | 23 s, 57 s | 8 s, 10 s |

The tries ran with frames that arrive at once, which moves these numbers a little.

| Tried | Seen | So |
| --- | --- | --- |
| Doubt what was said before the loss, and have no way in its place | After a dive the other is out of reach until its next word by sound | The one that lost the link still hears the other by sound. That it is heard there too is the best guess, and the other's next word confirms or corrects it |
| The same with that guess, and a link lost after three turns whatever its loss | A dive 3 s. With 70% loss in one direction 322 changes of a way in 30 minutes, against 17: three to six empty turns are common there, and each started a doubt | How long a silence means something depends on the loss |
| Remember for 10 minutes that a doubt was wrong, and have none meanwhile | 23 changes. But a radio that loses half of its frames is always in that state, so a dive from it took 20 s again, and 95 s through a third robot | Not taken |
| More turns the more a link loses, 1 in 1,000, 10,000 and 100,000 by chance | 49, 25 and 17 changes | 1 in 100,000. Over 40 teams 16 changes, before 18, and with 50% loss 85, before 120 |
| Any word that is written after the loss ends the doubt | Where a radio loses half of its frames the two notice up to some seconds apart. A word from between still names the dead radio, and it was taken for up to 47 s | Four times what the link cost |
| Those four times also where only one of the two had missed frames | The one that heard well notices after 3 s, and the other, with half of the frames lost, after 8. Its word from between ended the doubt, and the dead radio was taken for up to 40 s | 20 times what the other said, if that is more: 6 s on average, 9 s at worst. With 30% lost one way and 70% the other 8 s, and 23 s at worst |
| Those 20 times also once the other names another link | After a dive "I hear you by sound" costs 6.8 s, so it had to be 136 s younger than the loss. Until then a sound link that worked was only the last resort, for 116 s, and for a third robot that sent over it 111 s | Only while the other still names the lost link: 4 s at worst |
| Those 20 times also for the rest of the team, where the other costs less than four times as much | A robot further on sees no difference between a lossy link and another one. With two sound links, one of them slow, it had no use of the slow one for 240 s after the other broke | Only for the robot that lost the link: 48 s, and no other number changed much |
| 20 times for all | Where single directions break, a wrong guess lasts longer: ways over a dead link last 7 s on average, in place of 4 s | Only where the other misses more |
| No way where the first one hears nothing of the other | A robot was out of reach for up to 45 s though a way worked, and for 128 s with loss. Before #494 never, and 10 s | The last resort. Then never, and with loss 2 s in 120 teams and 27 s in 120 others |
| Doubt whenever the best link becomes one that costs more | Of two radios that lose half of their frames, one of which works one way, the dead one was taken for 3 to 9% of the time, though nothing broke | A robot knows by itself which link it lost: 0.03% |

What it costs:

- A robot that dies behind a link with loss is noticed later. Over two hops by radio 4.4 s in place of 3.3 s with one frame in five lost, and 8 s in place of 3 s with half. By sound 86 s in place of 67 s, and 169 s in place of 62 s. In return such a robot is no longer taken for lost while it lives: with half of the frames lost by sound it was out of reach for 48% of the time, now for 2.5%.
- The loss is that of the last frames, so a short fade counts too. After one of two turns or more a death is known after 6 to 8 turns, before 2 to 3. A link that fades before it is gone is noticed last: by sound, fading over 40 turns of 9.6 s, after 112 s on average and 192 s at worst from the last frame that could arrive. The longest wait is 34 turns: 17 s by radio, 5.5 minutes by sound with three robots in turn, 18 minutes with ten.
- Where only one direction breaks, the one that is left is not used until its hearer says again that it works: 55 s on average where that word comes by sound and values wait too, 10 s where none do.
- Where two sound links differ in speed and the faster one breaks, the robot that lost it takes the slower one, which only the other hears, after 94 s on average and 145 s at worst, before 76 s and 100 s.
- Where that leaves no other way, the doubted one stays as the last resort, and `latency_s` says 1350 s, the highest cost there is.
- From 80% loss in one direction on there are more changes than before: 10 in 30 minutes, before 1, and 36 with 90%, before none, as the average of the loss does not get above 71%.
- After a break further on, two robots can each take the other for the way until both know of it. In 320 random teams that took 1 to 2 s on average where it happened, and 10 s at worst. With one frame in five lost the longest was 105 s, before 38 s, and the mean in one set of 120 teams 9 s.
- In those teams a way that goes over a dead link lasts 3 s on average where links broke both ways, before 7 s. Where single directions broke it is 4 s, before 5 s, and with loss 8 s, before 6 s, as such a team is one where the guess of row 30 is often wrong.

## What silence taught

Row 31 as built (#472): the command key `team.silent_until` of the Core, given by the node `StaySilent`.

| Tried | Seen | So |
| --- | --- | --- |
| Keep a silent robot in the graph and only lead no way through it | A robot that died beside it stayed in reach for as long as the silence, up to a day: the silent one had said that it hears it, and that never got old | What it heard still shows the way to it, and no longer that others are there. So no way leads through it, and the word of a robot that only it hears does not count |
| Pass the last word on once, as any beacon | It is the last, so who misses it is told by nobody: with half of the frames lost, one robot in ten never knew. Such a robot takes the silent one for a way | It is passed on again and again |
| Pass it on again like the beacon of a robot that somebody does not hear | Six robots by sound, 30% of the frames lost: it is in 19% of all frames, as who missed it does not hear the robot any more, and all the others try to help | The first time like any beacon, then as row 35 does, in room that is left and first in one frame of 16. It is in 2.5% of the frames, and as many robots know it: 98% after 2 minutes |
| Pass it on for good | A robot that joined a day later was told of a silence long over, and logged that it begins | Only while the silence lasts |
| End the silence when the key is gone | A command stands for 2 s after its last write. The others heard a last word of 0 s, and never that the robot speaks | It ends at the time in the key, for the robot and for the others |
| Let the links speak from the moment they open | A robot that restarted into a quiet fallback tree spoke first: one frame, or ten a second while that tree waited for telemetry | No link gets a frame before the first tick of the tree, or the first of a Core that flies nothing. A robot that waits for telemetry after a restart is unheard for up to 10 s longer |
| Keep the silent robot in reach through those that hear it | One that missed the last word knows it from a third robot, and lost the way when the third left | The word itself keeps it in reach, until its time is over |
| Say the last word once in a team of two | Nobody is there to repeat it: with 30% of the frames lost, one in three took the silent robot for lost | So it is: a second last word would be one more frame that gives the robot away. The guide says so |
| One more byte in a beacon of 32 bytes | It fits with six neighbours numbered above 16 and no longer with seven, and then there is no last word. The log says that the beacon does not fit | It goes in parts, and the robot is silent once the last of them is out |
| How long it lasts, in one byte as for a command | Rounded to the nearest it can end 2% too early for the others, and they take the robot for lost while it is still silent | Rounded up, to a day at the most |
| A silent robot whose time is over | It needs a turn to speak again, and is not lost before | Row 13 counts from the end of the silence |

| Question | Taken | Instead of |
| --- | --- | --- |
| What the key holds | Until when, by the Core's clock. It stays the same from tick to tick, so a later one is a new silence with a last word of its own | The seconds that are left, which change in each tick |
| What the last frame of a link holds | The beacon first, then as many values as fit | The beacon alone |
| What `team.peers` says | `speaks_in_s`, the seconds until it speaks again at the latest, and empty for all others. The rest stays as at the last word | A time of day (row 17) |

## What it took to send first what is read

Row 20 as built (#51). In a frame the keys that a robot in reach reads take turns with the robot's name and
its list of topics. The other shared keys come last, in room that is left, and first in one frame of 16. While
nobody in reach is known to read any, all of them take turns.

| Tried | Seen | So |
| --- | --- | --- |
| A list of its own, topic 1, with two hashes for each key that is read | It is empty for most robots and takes 8 bytes and a turn all the same. On frames of 32 bytes fewer beacons fitted beside it: a robot two links away was last heard 38 s ago, where at most 22 s were allowed, and four tests of the map failed | A tree reads only keys that its own robot shares too, so what it reads is one bit in the list of its topics. No byte more, and no test of the map changed |
| Not to send a key that nobody reads, as row 20 had it | A mission that needs the key in its first tick failed at once, so it read nothing again, the key was never sent and the mission could never start. A silent robot got nothing more from one that had started again, as it may not say what it reads. Nor did a robot at the end of a one-way link, against row 29 | What nobody is known to read goes last, as such beacons do (row 35) |
| Only in room that is left | In a frame of 32 or 64 bytes the name and the list of topics leave none, so by sound the key still never came | First in one frame of 16, and in turn while nobody is known to read any key |
| Take a robot that has not said what it reads for one that reads nothing | A list with more than two topics does not fit in 32 bytes, and where one is heard only through others its list never comes. What such a robot reads would always come last | It counts as a reader of every key until it says, and again after it has started again |
| Send first what any robot is known to read | Out of reach it hears nothing, and the link has other use for the room | Only while it is in reach and its last word says that it hears this robot. So one that went silent on purpose still gets first what it read |
| The keys of the mission alone | The fallback tree would start with nothing and wait for a turn | Those of the fallback tree too, while it may follow |

How old the one key is that another robot reads, on average, by sound with a turn of 9.6 s:

| Shared keys, bytes in a frame | All in turn | First the one that is read |
| --- | --- | --- |
| 2, 32 | 16.8 s, and 31 s with 30% of the frames lost | 12.3 s, and 25 s |
| 5, 64 | 9.6 s, and 19 s | 6.6 s, and 13 s |
| 20, 200 | 7.2 s, and 15 s | 7.8 s, and 16 s: nearly all had fitted before |

What it costs:

- Without the one frame of 16 the read key would be 10.8 s old and not 12.3, or 6.0 and not 6.6. With one of 8 it
  is 13.8 s and 7.2 s.
- Frames are no shorter than before where there is room for every key.
- A key that a new mission reads comes first one turn of each robot later, as the others have to hear of it. In
  small frames, where another robot reads another key, it may take 16 turns or more until then, so a mission
  should wait for it and not fail.
- A robot that goes silent right as its mission starts says what it reads in its last frame, if that has room
  beside the beacon. With 32 bytes it has none, and the others go by what it read before.
- Only a key that a robot shares too can be marked. Poseidon C2 has no tree and need not share what it wants to
  see: ADR 0022 row 4a.
- A value that is read goes first on every link, and not only on the best one to its reader (#171).

## What shorter numbers took

A field of a type says how many decimals another robot gets: `POSEIDON_DECIMALS(GeoPosition2D, latitude, 6)`
(#538). The Core rounds the number to them and sends it as an int. A frame of 32 bytes has 21 for the content of its
one value.

| Bytes | Before | Now |
| --- | --- | --- |
| A contact with the ID 1, off Rhode Island, course and speed known | 42 | 15 |
| The longest of a vessel below 82 m/s: an ID above 134 million, such as an MMSI, and a longitude beyond 134 degrees | 42 | 20 |
| A position | 16 | 8, or 9 |

| Considered | Why not | So |
| --- | --- | --- |
| 4 bytes for each number, as this ADR first counted | The two flags for a course and a speed that may be missing were forgotten: 22 bytes, one too many | Bytes by how large the number is |
| A field that is a C++ `float` goes as 4 bytes | It is 22 bytes too, and the vehicle's own position is then good to a metre at best as well, as it is the same type | A hint for the link alone: on its own robot a value keeps all it has |
| A range and a number of bytes, such as -90 to 90 in 4 | A number outside is lost, and the author of a type has two numbers to find for each field | Decimals alone. A larger number takes more bytes and none is refused |
| A step, such as 0.000001 | 41.515123 comes back as 41.515122999999996 | Ten to a power, by which it divides: 41.515123 |
| A type of its own for the field, `Decimals<6>` in place of `double` | Every formula that uses the field has to convert it first | A line beside `POSEIDON_STRUCT` |
| The hint on the key, beside its max age | A contact has four numbers in two structs, and the key would have to name each | On the field, as its name and default are |
| An int by the range of its C++ type | An `int32_t` and an `int64_t` are one type here (ADR 0011, S2), so two robots could read different bytes | By its size: the 1 of the simulator's target takes 1 byte, and a ship's MMSI 5 |

- Two robots whose types differ in decimals do not read each other's key, and both log it, as with any other difference.
- An int beyond 2^55 now takes 9 or 10 bytes, before 8.
- Times and the lengths of texts and lists are as before.
- The robot's name and role did not fit in 32 bytes, and a mission reads a key by the role. So by sound alone nothing
  was read until they went in parts.

## What it took to send a name in parts

#611: what does not fit in a frame of a link is cut as "The frame" says, which had room for it from the
start, so its version stays 5. A part takes turns with the other values, so a long one holds nothing up.

| Tried | Seen | So |
| --- | --- | --- |
| Cut the newest value at each turn | A key that is written in each tick has another value before the second part goes, so no value ever arrives whole | A value of which a part is out is sent to its end. Then comes the newest |
| Name and list of topics in turn for good, as before | In parts they take three of four turns from the contact. With three robots and two keys it is 17.6 s old on average, not 6.8. Beacons that shared a frame with a value lost their room too, and three tests of the map failed | In turn five times after a meeting and after a change, then last, as what nobody is known to read (row 20) |
| Two or three times in place of five | With 30% of the frames lost, one of two robots knew the other's name only after 1750 s, when it came by in the frames of what goes last | Five: 176 s at worst. Eight is no better there, and with half of the frames lost 546 s in place of 683 s on average |
| Send a value to its end however old it is | One of 2000 bytes that had waited for an hour went on for 117 frames before a new one could start. A read text of 400 bytes that is good for 60 s never arrived fresh, and the contact beside it was 9.9 s old in place of 3.6 s | A value past its max age is given up (row 5). After three in a row the log names the key and says what to do |
| Put a key last that was too old three times in a row | While two robots meet, the link is busiest. A text of 80 letters was too slow only then, and never arrived again: 0 times in place of 201 | The key stays in turn. One that is always too slow costs the others those turns until its author acts on the log |
| Drop what is open for any part of another value | A part that came late or twice threw away a newer value: with 30% of the frames repeated 3975 values arrived in place of 4581 | An older part is ignored, by row 16 |
| Start a value again when the frames of the link get larger or smaller | Over a link whose frames have 32 and 40 bytes in turn no name arrived in 600 turns | Only when a part no longer fits: 7 turns |
| Join by source, topic and sequence alone | Two links with other frames cut one value in other places, and each drops the other's parts | Each link of the sender has its own. Those numbered 3 share one (row 34) |

How long until every robot knows the name, role and list of each other, and how old the one key is that another robot
reads, on average. By sound, a turn of 3.2 s for each robot, five shared keys, the name `scout-1` and the role `scout`:

| Robots, frames lost | All known after | Age of the key, all in turn | Age now |
| --- | --- | --- | --- |
| 3 | 93 s | 19.9 s | 6.8 s |
| 3, 30% | 324 s, 739 s at worst | 37 s | 12.3 s |
| 16 | 509 s | 113 s | 43 s |
| 16, 30% | 3680 s | 220 s | 88 s |

- A meeting is when a robot says for the first time that it hears this one, or again after it had not, or after a start.
  One that hears this robot and cannot say so gets the name with what goes last, in one frame of 16.
- A robot keeps 256 KiB of parts for each sender, each counted with 64 bytes more than it has, and drops the oldest
  first. That is up to 450 KB of real memory. It drops parts an hour after the last one came. So a sender that never
  ends a value costs no more.
- On frames of 32 bytes 256 parts are 4352 bytes. With one turn in 10 s that takes 43 minutes or more, and one lost
  part of a value that changes loses the value. A name does not change, so a lost part comes in the next round.
- A long name is as slow: a role of 25 letters takes 141 s in place of 64 s to be known among three robots.

## What a mission reads of its team

Step 3 of the map (#50, #445): the key `team.peers`.

| Question | Taken | Instead of |
| --- | --- | --- |
| Which robots are in it | Every one that has said who it is since this Core started, by number. Two with one number are left out, as nothing of either is read | Only those in reach: then a mission cannot tell a silent robot from none (row 25) |
| Heard directly, and the way | Two fields. `direct`: this robot hears it itself. `path`: the best way, empty when there is none. A robot heard by sound may be reached faster through another | One field for both |
| Last heard | `silent_s`, the age of the last word from it. Any frame of its own counts, and a beacon of it that another robot passes on, with the time that took. The list is written in every tick, so the age is right to a tick | A time of day, for which clocks would have to agree (row 17) |
| Its ID, name and role | From topic 2, so as last heard directly on a link with room for them, and maybe old when `direct` is false. Its number is always there | Left out of the list until they are known |
| Its mission state | Idle, running or recovering: what flies (ADR 0007), with the next frame after it changed. A number that this Core does not know reads as nothing | How the last mission ended. The byte has values left for it, when a reader comes |
| The throughput of the path | Not built: a beacon says what a hop costs, and not how much it carries (#131) | A field that is empty for every robot further on |
| Who holds control | `holder`, the number and the name: see "Who holds control of a robot" | The number alone, which the reader would have to look up |
| How it gets to a tree | As the telemetry of an Io of the Core's own, `team`. So the compiler, the catalog of types and the defaults of ports know it as they know any key, and it is empty where no links are open | A fourth kind of key |

## Who holds control of a robot

The last step of the map (#50, #497): `holder` in `team.Peer`.

| Question | Taken | Instead of |
| --- | --- | --- |
| How a beacon says it | By the number of the operator, one byte that the frame had from the start | The name with "who it is" (topic 2): it does not fit in a frame by sound, and only a direct neighbour hears it. A hash of the name: 4 bytes in place of 1, and a command needs the number anyway (ADR 0020). The place in the list: one name added at the top gives everybody after it another number |
| An operator without a number, on a robot with links | **D** The Core does not start, and names them all. Without links nobody needs one | It starts and says "somebody": the mistake then shows at sea |
| Whose name goes with the number | That of this robot's own authority file. Where the check says that the two files differ, only the number, and both Cores log it once: a wrong name is worse than none | The name from the own file in any case |
| What counts as a difference | A number, a name or a role. Not the lease or the succession, which may well be a robot's own | The whole file: a comment would be a difference |
| A robot whose ID is not known: heard only through others, or whose name has not arrived yet | The files were not compared, as the check goes with the ID in topic 2, which does not travel on yet (#190). The name is that of the own file, and may be wrong. Seen with 32-byte frames and two swapped numbers. The same holds for a robot that has started again with another file, until it says anew who it is | No name for it, though most teams have one file |
| A holder that has gone silent | Is still shown, as it holds control until another takes it (ADR 0003). Whether it is heard comes with the first who asks, #176 | A bit for it now: each lapse and each return would be a new beacon for everybody |

## Revisit when

- A topic is sent once a second or more often, and copies of it wait for hours: with half a turn of the
  sequence between two in doubt, row 16 can take the older. The next fresh value puts it right. With
  every rounding the wrong way this begins at two hours for ten a second, and at 19 for one.
- A slow link needs more than 16 robots: send what changed, or route by distance alone.
- Robots in the middle may not be trusted with what they carry (#54).
