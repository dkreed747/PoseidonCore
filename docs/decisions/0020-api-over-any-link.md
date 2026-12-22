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
| 8 | A robot out of the client's reach | The client picks as a robot does (row 17): it gives the request to the one Core with the best path, or to all when that may be too late. A Core without a path says so at once, and the client tries the next |
| 9 | Who may command | Only the robot commanded decides. The request names the operator it came from. The carrier is not asked and gains no rights |
| 10 | Sent twice, or by two paths | The robot's reply cache answers a repeat (ADR 0012), a stop's too |
| 11 | Overtaking | A start or an edit given before the last stop that the robot obeyed is refused, whoever sent it. A robot in the middle drops those that wait when a stop passes. The age in the frame says when each was given. Where its rounding leaves a doubt, the stop wins |
| 12 | No path | A command is refused at once. With `--wait 10m` the mesh holds it that long, in place of the label's seconds. A late one never runs |
| 13 | The lease | Lasts at least three round trips of the path: the 10 s of ADR 0003 would lapse between two frames of sound. Once lapsed, the last holder's next command takes control back, if nobody else has. So a dive or a wait does not lose it |
| 14 | On a slow link | A start names a mission by the first 8 bytes of its hash. So load missions while the link is fast, and start them when it is slow |
| 15 | Reading and writing keys | A client may read any world key. It may write only a key that the mission declares as set by the operator, and only while it holds control. So telemetry and commands keep their one writer |

## Time

| # | Call | Decision |
| --- | --- | --- |
| 16 | How urgent a command is | **D** One number on every operation, `within_s`. A stop has the smallest. The mesh has no other notion of urgent |
| 17 | Which way | **D** The best one (ADR 0019). When three times the path's expected time is more than what is left of `within_s`, or there is no path, every link and path at once. Each robot on the way decides again with the time that is left |
| 18 | Which first | Commands before values, and among commands the one with the least time left |
| 19 | A lost frame | Each robot that holds a command repeats it once a turn, until it sees the reply or the time is over |

So a start and a stop follow one rule. The prototype sent a command to a UUV, 400 times for each
number:

| Case | Best way only | Every way | This rule |
| --- | --- | --- | --- |
| Under water, wanted within 15 s | 69% in time, 34 bytes of sound | 81%, 50 bytes | 82%, 41 bytes |
| Under water, wanted within 60 s | 100%, 34 bytes | 100%, 51 bytes | 100%, 34 bytes |
| Surfaced, wanted within 60 s | 100%, none | 100%, 8 bytes | 100%, none |
| Under water, 70% of frames lost, within 60 s | 79%, 139 bytes | 95%, 146 bytes | 89%, 145 bytes |

Row 18 was not measured.

## Stop

| # | Call | Decision |
| --- | --- | --- |
| 20 | What it is | **D** The end of a mission, not an emergency stop. The Core ticks too slowly for that. Emergency stopping is the platform's full responsibility (`docs/platform.md`), and the CLI and the docs never promise it |
| 21 | From whom | Anyone, always (ADR 0003) |
| 22 | Its exceptions, all of them | It is always offered, whatever the path. It is never too old and never dropped for having no path. In all else it is a command with a small `within_s` |
| 23 | Until when | **D** Until the robot confirms it or the operator calls it off. The operator sees "not confirmed". While nobody has a path to the robot, repeats thin out to one turn in eight |
| 24 | Calling it off | By who gave it, or who holds control. That goes every way as a command of its own, and each robot that holds the stop drops it. One out of reach may still deliver it, and the CLI says so |
| 25 | A stop that arrives late | It ends what ran when it was given. A mission clearly started after it goes on, and the reply says so. This adds to ADR 0012 row 19, which stands for a stop given directly. Whoever starts a mission on a robot sees the stops that wait for it |

A robot out of everyone's reach cannot be stopped from outside. With the station's radio at 1.5 km,
16 of 24 stops given at minute 20 took 20 minutes or longer. The robot's constraints, its fallback
and its platform cover that time.

## What fits over sound

100 bit/s in 32-byte frames, one way over one hop:

| Operation | Bytes | Takes |
| --- | --- | --- |
| Stop, start, state, a small key | one frame | 2.6 s |
| A start in Triton's own form, with a 32-byte hash and two UUIDs | 72, three frames | 7.7 s |
| Save a 64 KiB mission | 65,536 | 87 min |

An operator waits for the answer too. With three robots taking turns that is up to about 20 s, and
more for each hop.

## Revisit when

- An operator needs a large operation on a slow path badly enough to wait: offer it with its time.
- Names must be proven, not just stated: signing (#56) costs a slow link 64 bytes or so for each command.
