# ADR 0020: Every API operation says what it needs, and the link decides what is offered

Dec 21, 2026 · @Devon Reed · status: proposed. Calls marked **D** were made by Devon in the design session, the rest are defaults for Devon to confirm

One ground station reaches every robot (ADR 0019). Over a fast path an operator can use every
operation their role allows. Over a slow one, those that fit.

```mermaid
flowchart LR
  op["Operation<br/>request, reply, how long it is of use"] --> fit{"Fits the path<br/>in time?"}
  path["Path to the robot<br/>speed, delay, loss"] --> fit
  role["Role (ADR 0003)"] --> may{"Allowed?"}
  fit -->|yes| may -->|yes| offered["Offered"]
  fit -->|no| slow["Shown, with the time it would take"]
```

```proto
message StartMissionRequest {
  option (operation) = {key: "execution/start" request_max: 4096 least: 64 within_s: 60};
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Labels | **D** Every operation is labelled with the capacity it needs |
| 2 | Where | A Protobuf option on its request, so it is in the contract and any language reads it |
| 3 | What it says | The largest request the server takes, the least bytes a useful request and reply need, and the seconds the answer is of use. No classes such as "bulk" |
| 4 | What the operator sees | **D** What the path and their role allow |
| 5 | How that is judged | Offered: `least` arrives in time. Sent: this request, at its real size. A reply that turns out too large is refused by the robot, with its time. The rest stays visible with the reason, and the CLI refuses at once: `library/save needs 87 min on this path` |
| 6 | One label, three uses | The server refuses a larger request before it parses it (#80), the client takes its timeout from it (#131), and the mesh drops a command that is older |
| 7 | How a client knows | Each Core publishes its peers and the capacity of the path to each: the same list as `team.peers` |
| 8 | A robot out of the client's reach | Every Core that knows it answers on that robot's own keys: it carries the request, or says at once that it has no path. The client library asks them all and takes the first real answer |
| 9 | Who may command | Only the robot commanded decides. The request names the operator it came from. The carrier is not asked and gains no rights |
| 10 | Sent twice, or by two paths | The robot's reply cache answers a repeat (ADR 0012), a stop's too, so an old stop cannot end a newer mission |
| 11 | Overtaking | A start or an edit given before the last stop that the robot obeyed is refused, whoever sent it. A robot in the middle drops those that wait when a stop passes. The age in the frame says when each was given |
| 12 | No path | A command other than stop is refused at once. With `--wait 10m` the mesh holds it that long, in place of the label's seconds. A late one never runs |
| 13 | The lease | Lasts at least three round trips of the path: the 10 s of ADR 0003 would lapse between two frames of sound. Once lapsed, the last holder's next command takes control back, if nobody else has. So a dive or a wait does not lose it |
| 14 | On a slow link | A start names a mission by the first 8 bytes of its hash. So load missions while the link is fast, and start them when it is slow |
| 15 | Reading and writing keys | A client may read any world key. It may write only a key that the mission declares as set by the operator, and only while it holds control. So telemetry and commands keep their one writer |

## Stop

| # | Call | Decision |
| --- | --- | --- |
| 16 | From whom | Anyone, always (ADR 0003) |
| 17 | Which way | Over every link and path at once, ahead of everything. The one exception to "always the best link". **Asked of Devon, not answered yet** |
| 18 | Until when | Repeated until the robot confirms it, in at most one frame of three, so it cannot fill the link. The operator sees "not confirmed". It ends after 10 minutes, or when the operator calls it off |
| 19 | No path | Held for those 10 minutes, unlike other commands |

A robot out of everyone's reach cannot be stopped from outside. Its constraints, its fallback and
its platform cover that time.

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
