# ADR 0020: Every API operation says what it needs, and the link decides what is offered

Dec 21, 2026 · @Devon Reed · status: proposed. Rows marked **D** are calls by Devon, in the design session or in his review of the prototype. The rest are defaults

One ground station reaches every robot (ADR 0019). Over a fast path an operator can use every
operation their role allows. Over a slow one, those that fit.

```mermaid
flowchart LR
  op["Operation<br/>request, reply, how long it is of use"] --> fit{"Fits the path<br/>in time?"}
  path["Path to the robot<br/>latency, throughput"] --> fit
  role["Role (ADR 0003)"] --> may{"Allowed?"}
  fit -->|yes| may -->|yes| offered["Offered"]
  fit -->|no| slow["Shown, with the time it would take"]
```

```proto
message StartMissionRequest {
  option (operation) = {key: "execution/start" request_max: 4096 least: 64 within_s: 60};
message StopMissionRequest {
  option (operation) = {key: "execution/stop" request_max: 512 least: 64 within_s: 1};
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Labels | **D** Every operation is labelled with the capacity it needs |
| 2 | Where | A Protobuf option on its request, so it is in the contract and any language reads it |
| 3 | What it says | The largest request the server takes, the least bytes a useful request and reply need, and `within_s`: how soon it should arrive. No classes such as "bulk" or "urgent". The last two come with their first reader, #131 |
| 4 | What the operator sees | **D** What the path and their role allow |
| 5 | How that is judged | Offered: `least` arrives within `within_s`. A stop is always offered (row 22). Sent: this request, at its real size. A reply that turns out too large is refused by the robot, with its time. The rest stays visible with the reason, and the CLI refuses at once: `library/save needs 87 min on this path` |
| 6 | One label, many uses | The server refuses a larger request before it parses it (#80), and the mesh picks the ways and the order by it (rows 17 and 18) and drops a command that is older. A client waits that long for the reply, and never less than three round trips of the path (#131) |
| 7 | How a client knows | Each Core publishes its peers and the capacity of the path to each: the same list as `team.peers`, with the path's latency and throughput (ADR 0019 row 24) |
| 8 | A robot out of the client's reach | The client picks as a robot does (row 17): it gives the request to the one Core with the best path, or to all when that may be too late. The robot it is for is part of the key: `poseidon/<carrier>/v1/to/<robot>/execution/stop`. So a Core that carries nothing never takes it for its own. A Core without a path says so at once, and the client tries the next |
| 9 | Who may command | Only the robot commanded decides. The request names the operator it came from. The carrier is not asked. An honest one gains no rights: see "What is trusted" |
| 10 | Sent twice, or by two paths | The robot's reply cache answers a repeat (ADR 0012). To build (#191): a stop's reply is cached too, and the Core that first gets a stop without a request ID gives it one |
| 11 | Which was given first | The age in the frame says it. Of a stop and a start or an edit the later one counts, whoever sent it and whichever arrives first. Where the ages leave a doubt, the stop counts as the later one, and the reply says so. "Two commands that waited" has the details |
| 12 | No path | A command is refused at once. With `--wait 10m` the mesh holds it that long. The limit travels in the frame, in place of the label's seconds, so every robot on the way and the one commanded judge by it. One past its limit, as well as its age can tell, never runs |
| 13 | The lease | Lasts at least three round trips of the path: the 10 s of ADR 0003 would lapse between two frames of sound. Once lapsed, the last holder's next command takes control back, if nobody else has. So a dive or a wait does not lose it |
| 14 | On a slow link | A start names a mission by the first 8 bytes of its hash. So load missions while the link is fast, and start them when it is slow |
| 15 | Reading and writing keys | A client may read any world key. It may write only a key that the mission declares as set by the operator, and only while it holds control. So telemetry and commands keep their one writer. Reading is built: `blackboard/read` (ADR 0012, rows 27 to 30) |

## Time

| # | Call | Decision |
| --- | --- | --- |
| 16 | How urgent a command is | **D** One number on every operation, `within_s`. A stop has the smallest. The mesh has no other notion of urgent |
| 17 | Which way | **D** The best one (ADR 0019), and every link and path at once when that may be too late. A default: it may be when three times the path's expected time is more than the time left, or there is no path. Each robot on the way decides again with the time that is left |
| 18 | Which first, and how many | The command with the smallest `within_s`, and among equals the newest. So a fresh stop goes before one that has waited for a robot out of reach. On a slow link commands come before values, but not in two turns in a row while a value waits. A robot sends one stop for each target (row 23). It holds at most 16 other commands and refuses more |
| 19 | A lost frame | Each robot that holds a command repeats it once a turn, until it sees the reply or the time is over |

So a start and a stop follow one rule. The prototype sent a command to a UUV, 400 times for each
number:

| Case | Best way only | Every way | This rule |
| --- | --- | --- | --- |
| Under water, wanted within 15 s | 69% in time, 34 bytes of sound | 81%, 50 bytes | 82%, 41 bytes |
| Under water, wanted within 60 s | 100%, 34 bytes | 100%, 51 bytes | 100%, 34 bytes |
| Surfaced, wanted within 60 s | 100%, none | 100%, 8 bytes | 100%, none |
| Under water, 70% of frames lost, within 60 s | 79%, 139 bytes | 95%, 146 bytes | 89%, 145 bytes |

The first three rows are with 10% of the frames lost. The order in row 18 was not compared with others, its limits were: see "Two commands that waited".

## Stop

| # | Call | Decision |
| --- | --- | --- |
| 20 | What it is | **D** The end of a mission, not an emergency stop. The Core ticks too slowly for that. Emergency stopping is the platform's full responsibility (`docs/platform.md`), and the CLI and the docs never promise it |
| 21 | From whom | Anyone, always (ADR 0003) |
| 22 | Its exceptions, all of them | It is always offered, whatever the path. It is never too old, never dropped for having no path, and wins a doubt about the order (row 11). In all else it is a command with a small `within_s` |
| 23 | Until when | **D** Until the robot confirms it or the operator calls it off. The operator sees "not confirmed". For each target a robot sends only the newest stop it holds, and the reply to that one confirms the older ones. It keeps one older stop for each operator, unsent, in case the newest is called off. While nobody has a path to the robot, repeats thin out to one turn in eight |
| 24 | Calling it off | By who gave it, or who holds control. One from an operator who is not listed (number 0) only by who holds control, since all of those share the number. That goes every way as a command of its own, and each robot that holds the stop drops it and does not take it again. If it holds an older one from somebody else, it sends that one from then on. So nobody loses their stop by another's call. One out of reach may still deliver it, and the CLI says so |
| 25 | A stop that arrives late | **D** A start given later wins over an older stop: that mission goes on, its fallback included, and the reply says so. Anything else the stop ends, also a fallback that no later start led to. ADR 0012 row 19 stands: a stop given directly has no age and always works. Whoever starts a mission on a robot sees the stops that wait for it |

### Two commands that waited

An age is good to about 2.3% for each hop, plus half a second. So a robot can tell which of two
commands came first when they were given further apart than both errors together: about 15 s after
five minutes and 29 s after ten, with one hop each. Closer than that the stop wins, and the
operator starts again. A robot also refuses a start given before its Core came up, since it no
longer knows what it obeyed before.

One scout held a start and the other a stop until the UUV came back, 400 times for each line:

| Given | Held 1 min | 5 min | 10 min |
| --- | --- | --- | --- |
| A stop 2, 4 or 10 s after the start: the start won | never | never | never |
| A start 30 s after the stop: the stop won | never | never | 27% |
| A start 60 s after the stop: the stop won | never | never | never |

Stops that wait for robots that are gone must not silence the rest. The contacts at the UUV were
21 s old with none waiting. With 16 stops waiting for 16 robots they were 35 s old by row 18 and
1058 s without its limits. A fresh stop to the UUV arrived after 10 s in both, at worst 29 s and 20 s.

A robot out of everyone's reach cannot be stopped from outside. With the station's radio at 1.5 km,
16 of 24 stops given at minute 20 took 20 minutes or longer. Its platform, the conditions in
its mission and its fallback tree cover that time.

## What is trusted

The team trusts its network and signs nothing yet (#56). The mesh makes that trust reach further:

- Today whoever reaches a Core's port commands that Core. With the mesh, whoever can send on any link of any robot, a sound modem in the water included, commands every robot.
- The operator is a number in the frame. A robot in the middle, or anyone who sends on a link, can write another operator's number or answer for another robot.
- Each robot finds an operator's role in its own authority file. Two files that differ give one number two roles, with no attacker at all. So each Core tells a check of its file at the first meeting (ADR 0019, topic 2), and a difference is logged and shown on both.

## What fits over sound

100 bit/s in 32-byte frames, one way over one hop:

| Operation | Bytes | Takes |
| --- | --- | --- |
| Stop, start, state | one frame | 2.6 s |
| A start in Triton's own form, with a 32-byte hash and two UUIDs | 72, three frames | 7.7 s |
| Read a key in Triton's own form, such as the battery or the position | 41 or 38, and back 44 or 56, two frames each way | 5.1 s |
| Read all 17 keys of the demo | 20, and back 516, 17 frames | 43.5 s back |
| Save a 64 KiB mission | 65,536 | 87 min |

An operator waits for the answer too. With three robots taking turns that is up to about 20 s, and
more for each hop.

## Revisit when

- An operator needs a large operation on a slow path badly enough to wait: offer it with its time.
- Names must be proven, not just stated: signing (#56) costs a slow link 64 bytes or so for each command.

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 13: a holder that went silent and comes back has control as before, if nobody took it. Any request of its own renews the lease.
