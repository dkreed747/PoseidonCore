# ADR 0003: Authority: named principals, a lease, succession and rank

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand

Replaces "one holder, taken by any client" (log: Station handoff).

```mermaid
stateDiagram-v2
  [*] --> Unheld
  Unheld --> Held: take, role operator or above
  Held --> Held: holder renews the lease
  Held --> Unheld: release
  Held --> Held: pass to another operator
  Held --> Lapsed: lease runs out
  Lapsed --> Held: take, old holder or on the succession list
  Held --> Held: take by a higher role
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Identity | **D** A principal is a name with a role, listed in an authority file on the vehicle. Unsigned. The wire reserves a credential field, so signing later changes how a name is proven, not what it may do |
| 2 | Losing control | **D** The holder renews a lease. Lapsed: the succession list may take. A higher role may take at any time |
| 3 | Stop | Accepted from anyone, listed or not, always |
| 4 | Unlisted client | Reads only |
| 5 | Roles | Three, ordered: `observer`, `operator`, `supervisor`. Only a supervisor sets constraints (ADR 0006) |
| 6 | Lease | `lease_seconds` in the file, default 10. Any request from the holder renews it. Clients send `authority/renew` when otherwise quiet. Longer on a slow path (ADR 0020 row 13) |
| 7 | No authority file | The Core serves reads and stop only, and says so at start. The demo ships a file |
| 8 | After a restart | Control is unheld. The restart policy flies without a holder |
| 9 | Core as principal | A peer Core or an agent is a principal like any other, with a role. Nothing in the rules names a kind |

## Authority file

```yaml
lease_seconds: 10
principals:
  - { name: station-1, role: operator }
  - { name: station-2, role: operator }
  - { name: lead, role: supervisor }
succession: [station-2]   # may take control once the lease has lapsed
```

## Multi-agent

- The summary and the future beacon carry holder, holder reachable (lease state) and whether succession is open: ADR 0002's takeover gaps 1 and 4.
- An agent adopting an orphaned peer is a principal on that peer's succession list taking a lapsed lease.

## Contract changes

Triton: a principal name replaces the random client ID, `authority/renew`, lease state in `GetMissionStateReply` and the summary, reserved credential bytes. CLI: `--as <name>`.

## Revisit when

- A link is shared with someone who should not command: build signing (credential checked offline against a trust root).
- Two roles are not enough to say who may edit against who may start.
