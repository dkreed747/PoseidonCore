# ADR 0003: Authority: named principals, a lease, succession and rank

Dec 15, 2026 · @Devon Reed · status: built, accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand

Replaces "one holder, taken by any client" (log: Station handoff).

```mermaid
stateDiagram-v2
  [*] --> Unheld
  Unheld --> Held: take, role operator or above
  Held --> Held: holder renews the lease
  Held --> Unheld: release
  Held --> Held: pass to another operator
  Held --> Lapsed: lease runs out
  Lapsed --> Held: take, any operator the succession list allows
  Held --> Held: take by a higher role
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Identity | **D** A principal is a name with a role, listed in an authority file on the vehicle, and proven by a secret: "How a name is proven". At first nothing proved it |
| 2 | Losing control | **D** The holder renews a lease. Lapsed: any operator may take, or only those that a `succession` names (S2). Dec 22, revises "the succession list may take". A higher role may take at any time |
| 3 | Stop | Accepted from anyone, listed or not, always |
| 4 | Unlisted client | Reads only |
| 5 | Roles | Three, ordered: `observer`, `operator`, `supervisor`. A supervisor may take control from an operator at any time. It was also to set the constraints, which the Core no longer has (ADR 0006) |
| 6 | Lease | `lease_seconds` in the file, default 10. Any request from the holder renews it. Clients send `authority/renew` when otherwise quiet. Longer on a slow path (ADR 0020 row 13) |
| 7 | No authority file | The Core serves reads and stop only, and says so at start. The demo ships a file |
| 8 | After a restart | Control is unheld. The restart policy flies without a holder. An operator takes control before it commands (S1) |
| 9 | Core as principal | A peer Core or an agent is a principal like any other, with a role. Nothing in the rules names a kind |

## Authority file

```yaml
lease_seconds: 10
principals:
  - { name: station-1, role: operator, number: 1 }
  - { name: station-2, role: operator, number: 2 }
  - { name: lead, role: supervisor, number: 3 }
succession: [station-2]   # once the lease has lapsed, no other operator may take control
```

A `number` is needed only by a robot with links, as other robots know an operator by it: ADR 0019, "Who holds control of a robot".

## How a name is proven

Dec 25, 2026 (#56). **D** Dec 25: each name has a secret, before 1.0.0. The rest is proposed.

```mermaid
sequenceDiagram
  participant C as Client, has the secret
  participant R as Core, has the key
  C->>R: catalog/identity, as lead
  R-->>C: who I am, and a challenge
  C->>R: execution/start, the challenge, signed
  R-->>C: OK
```

| # | Call | Decision | Instead of |
| --- | --- | --- | --- |
| P1 | What the file holds | A public `key`. The client has the secret (Ed25519). `poseidon key` makes both | The secret itself. Whoever reads the file of one robot then commands all that list the name, and the file cannot be committed |
| P2 | What is signed | The key the request is sent to, which has the Core's ID and the operation, a zero byte, and the request as serialized. The proof is appended as a second header, which a Protobuf parser merges into the first. So no language needs a canonical form | A proof over chosen fields, where one that is forgotten can be changed. An attachment, which the page of C2 and the mesh would have to carry |
| P3 | Why an old request does not work | The Core makes a random challenge every 30 s, takes the last two, and takes each proof once. A restart makes a new one | The time of day, as clocks differ. A counter, which a client would have to keep, and which two processes with one name would share |
| P4 | How a client gets it | In the header of any reply, when the request had another. The CLI asks for the identity first, so it costs no round trip | An operation of its own |
| P5 | Without a proof | A command and `authority/renew` get `UNPROVEN`. A read works and renews no lease. A stop works and its event names nobody | A refused read, which row 4 does not want |
| P6 | Two headers in one request | The name is checked again after parsing. The first header alone named the signer, and a second one inside the signed bytes made an operator the supervisor | |
| P7 | An operator without a key | The Core does not start, unless the file says `trust_names: true`. The demos do | To believe the name in silence |
| P8 | A secret the CLI cannot read | A stop goes out all the same. The first version sent none | |
| P9 | What it costs | 86 bytes for each request, 0.07 ms to sign and 0.09 ms to check, not on the tick. 1 MiB: 3 ms and 1.4 ms | |
| P10 | Over a slow link | A start with this signature takes six sound frames, and with a code of 8 bytes one. So commands through other robots get a short proof of their own, with #191 | |

Not covered: replies are not proven, nothing is encrypted, and a request held back on its way works for up
to a minute.

## Multi-agent

- The summary carries the holder and the lease state. The beacon carries the holder (#497). Whether the holder is reachable, and whether succession is open, are ADR 0002's takeover gaps 1 and 4 and wait for their reader (#176).
- An agent adopting an orphaned peer is an operator of that peer that takes a lapsed lease. If the peer has a succession list, the agent is on it.

## Contract changes

Triton: a principal name replaces the random client ID, `authority/renew`, lease state in `GetMissionStateReply` and the summary, reserved credential bytes. CLI: `--as <name>`.

## Revisit when

- Names change often enough that a new file and a restart on every robot is a burden: a credential checked offline against a trust root.
- Two roles are not enough to say who may edit against who may start.

## Small calls, confirmed by Devon on Dec 22, 2026

**D**, each one.

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | Nobody holds control, as after a restart | An operator takes control before it commands, and the refusal says so | The first command takes control, or every operator commands until one takes it |
| S2 | The holder has gone silent | Any operator may take control. A `succession` in the file narrows the operators to those it names. A supervisor always may, also after another supervisor | Only those the file names, and a file that names no successor and no supervisor is refused |
| S3 | A file that leaves nobody to take over from one of its principals | Refused, unless that is the only one that may command. Else a silent holder locks everyone out until a restart | Taken as written |
| S4 | Who saves a mission | The holder of control, as for an edit | Any operator, at any time |
| S5 | The length of a lease | 3 s to 1 h, 10 s if left out. A client renews with each summary, one a second | No limits |
