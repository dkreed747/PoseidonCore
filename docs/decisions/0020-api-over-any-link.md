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
  option (operation) = {key: "execution/start" request_max: 4096 reply_max: 256 within_s: 60};
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | The label | **D** Every operation is labelled with the capacity it needs. As a Protobuf option on its request, so it is in the contract and any language reads it |
| 2 | What it says | Largest request, largest reply, and the seconds the answer is of use. No classes such as "bulk": an operation fits if the path carries both within that time |
| 3 | One number, three uses | The server refuses a larger request before it parses it (#80), the client takes its timeout from it (#131), and the mesh drops a command that is older |
| 4 | What the operator sees | **D** What the path and their role allow. The rest stays visible, with the reason. The CLI refuses at once: `library/save needs 87 min on this path` |
| 5 | How a client knows | Each Core publishes its peers and the capacity of the path to each: the same list as `team.peers` |
| 6 | A robot out of the client's reach | The Core with the best path to it answers on that robot's own keys and carries the request. Clients do not change |
| 7 | Who may command | Only the robot commanded decides. The request names the operator it came from. The carrier is not asked and gains no rights |
| 8 | On a slow link | A start names a mission by the first 8 bytes of its hash. Robots, operators and requests have 2-byte numbers there. So load missions while the link is fast, and start them by name when it is slow |
| 9 | No path at all | The request is refused at once. With a wait, `--wait 10m`, the mesh holds it until it arrives or runs out. A late command never runs |
| 10 | Sent twice | The reply cache answers a repeat (ADR 0012), also when it comes by another path |
| 11 | Stop | Goes ahead of everything on every hop, from anyone, and is repeated until the robot confirms it |
| 12 | The lease | Lasts at least three round trips of the path. The 10 s of ADR 0003 would lapse between two frames of sound |
| 13 | Reading and writing keys | A client may read any world key. It may write only a key that the mission declares as set by the operator, and only while it holds control. So telemetry and commands keep their one writer |

## What fits over sound

100 bit/s, 32-byte frames, one hop, nobody else speaking:

| Operation | Bytes | Takes |
| --- | --- | --- |
| Stop, start, state, a small key | one frame | 2.6 s |
| The start request as it is today | 72 | 5.8 s |
| Save a 64 KiB mission | 65,536 | 87 min |

Three robots taking turns wait about 10 s for each frame.

## Revisit when

- An operator needs a large operation on a slow path badly enough to wait: offer it with its time.
- Names must be proven, not just stated: signing (#56) costs a slow link 64 bytes or so for each command.
