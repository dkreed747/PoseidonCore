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
| 4 | Unlisted client | Reads and stops only |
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

Dec 25, 2026 (#667, out of #56). **D** Dec 25: each name has a secret, before 1.0.0. **D** Jan 2, 2027: N1, N7, and that C2 forgets a secret when its tab closes. The rest are defaults.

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
| N1 | What the file holds | **D** A public `key`. The client has the secret (Ed25519). `poseidon key` makes both. A secret starts with `secret-`, so one that is pasted as a `key` is refused, and not committed unseen | The secret itself. Whoever reads the file of one robot then commands all that list the name, and the file cannot be committed |
| N2 | What is signed | The key the request is sent to, which has the Core's ID and the operation, a zero byte, and the request as serialized. The proof is appended as a second header, which a Protobuf parser merges into the first. So no language needs a canonical form | A proof over chosen fields, where one that is forgotten can be changed. An attachment, which the page of C2 and the mesh would have to carry |
| N3 | Why an old request does not work | The Core makes a random challenge every 30 s, takes one for a minute at most, and hears each proof once, whatever the operation. A copy of a renewal first kept a silent holder in control. The same bytes again get the first reply, a refusal too, as a client sends them when a reply is lost. A restart makes a new one | The time of day, as clocks differ. A counter, which a client would have to keep, and which two processes with one name would share |
| N4 | How a client gets it | In the header of any reply, when the request had another. The CLI asks for the identity first, so it costs no round trip | An operation of its own |
| N5 | Without a proof | A command and `authority/renew` get `UNPROVEN`. A read works and renews no lease. A stop works and its event names nobody | A refused read, which row 4 does not want |
| N6 | Two headers in one request | The name is checked again after parsing. The first header alone named the signer, and a second one inside the signed bytes made an operator the supervisor | |
| N7 | A name that may command, by its role or by `act` or `act_alone`, without a key | **D** The Core does not start, unless the file says `trust_names: true`. The demos do | To believe the name in silence |
| N8 | A secret the CLI cannot read, or not sign with | A stop goes out all the same, without a proof. The first version sent none, and the second none where OpenSSL refuses Ed25519. So OpenSSL makes no random number either: a stop needs one for its request ID | |
| N9 | What it costs | 86 bytes for each request, 0.07 ms to sign and 0.09 ms to check, once as it arrives and not on the tick. 1 MiB: 3 ms and 1.4 ms | |
| N10 | Over a slow link | A start with this signature takes six sound frames, and with a code of 8 bytes one. So commands through other robots get a short proof of their own, with #191 | |

Not covered: replies are not proven, nothing is encrypted (#665 over Zenoh, #666 over sound), and a request
held back on its way works for up to a minute.

## Rights for each operation

**D**, Dec 23 and 25, 2026 (#456). "Two roles are not enough to say who may edit against who may start" came true with the Poseidon agent, a program that may save a mission but not fly it unasked.

```yaml
lease_seconds: 10
alone_after_seconds: 120
principals:
  - { name: station-1, role: operator, key: 1f8a... }
  - { name: planner, role: observer, key: 77c2..., act: [library/save], act_alone: [execution/start] }
```

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| P1 | What a right is given for | **D** One operation of the API and one name, as in a fine-grained access token. A role stays what it was: who may hold control | A fourth role between observer and operator, which fits one program and no other |
| P2 | `act` | The operation is taken from that name whoever holds control. Any role can have it, so an operator can save while another flies | Only for observers |
| P3 | Nobody is there to say yes | **D** `act_alone` lists what the name may do then. Empty unless the operators agree on it beforehand | Nothing happens without a yes, or everything it may propose |
| P4 | When nobody is in control | After `alone_after_seconds` without a word from who held control, without a stop from anyone, and since the Core started or last stood still. The file has to say it, longer than the lease | The lease alone: ten seconds of a poor link, and the agent would take over |
| P5 | A stop while nobody holds control | It starts the wait again. Tried without: an agent with `execution/start` started a mission again right after a bystander had stopped it | The stop counts for the mission only |
| P6 | A save that would drop edits of a mission, ADR 0005 row 19 | It needs the right to `tree/edit` too, or control. Tried without: a program with `library/save` alone saved a file unchanged, and an operator's edits were gone without a word | The authority file warns of it |
| P7 | What has no right to give | Reading and stopping, which are everyone's, and control itself, which is the role's | A right to `authority/control`, a second way to say `operator` |

## Multi-agent

- The summary carries the holder and the lease state. The beacon carries the holder (#497). Whether the holder is reachable, and whether succession is open, are ADR 0002's takeover gaps 1 and 4 and wait for their reader (#176).
- An agent adopting an orphaned peer is an operator of that peer that takes a lapsed lease. If the peer has a succession list, the agent is on it.

## Contract changes

Triton: a principal name replaces the random client ID, `authority/renew`, lease state in `GetMissionStateReply` and the summary, reserved credential bytes. CLI: `--as <name>`.

## Revisit when

- Names change often enough that a new file and a restart on every robot is a burden: a credential checked offline against a trust root.
- A right must hold for one mission or one robot only, not for the operation as a whole.

## Small calls, confirmed by Devon on Dec 22, 2026

**D**, each one.

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | Nobody holds control, as after a restart | An operator takes control before it commands, and the refusal says so | The first command takes control, or every operator commands until one takes it |
| S2 | The holder has gone silent | Any operator may take control. A `succession` in the file narrows the operators to those it names. A supervisor always may, also after another supervisor | Only those the file names, and a file that names no successor and no supervisor is refused |
| S3 | A file that leaves nobody to take over from one of its principals | Refused, unless that is the only one that may command. Else a silent holder locks everyone out until a restart | Taken as written |
| S4 | Who saves a mission | The holder of control, as for an edit | Any operator, at any time |
| S5 | The length of a lease | 3 s to 1 h, 10 s if left out. A client renews with each summary, one a second | No limits |
