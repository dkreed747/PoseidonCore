# ADR 0002: Multi-agent support is a Core responsibility

Dec 14, 2026 · @Devon Reed · status: accepted

Supersedes the "distributed blackboard" line in the architecture doc. ADR 0019 replaces Q5 and
puts links and forwarding in the Core. ADR 0020 has the API over them.

## Decision

The Core lets a participant see its team and be seen. The tree decides what teamwork means: formations, task allocation and leadership are behaviors.

```mermaid
flowchart LR
  subgraph A["Participant A: Poseidon Core"]
    ta["Tree"] -->|"output port"| ownA["Owned instance"]
    repA["Replicas, read-only, aged"] -->|"collection port"| ta
    ta -->|"request key"| task["Tasking component"]
  end
  subgraph B["Participant B: Core, station, manned vehicle or agent"]
    ownB["Owned instance"]
    api["Client API + authority"]
  end
  ownA -->|"team topic, first if subscribed"| link["Links and routes (ADR 0019)"]
  ownB --> link --> repA
  task -->|"StartMission(args), adopt"| api
```

| # | Question | Decision |
| --- | --- | --- |
| Q1 | Where it lives | Core components. Protocol in Triton, so any participant can speak it |
| Q2 | Who writes shared data | One owner per instance. Peers hold read-only, aged replicas |
| Q3 | Many sources, one port | Keyed instances, as in DDS: source participant + instance key. A collection port delivers every instance in reach, tagged with source and age. Source filter on the binding. A node picks one if needed |
| Q4 | What a peer is | A participant: `poseidon/<participant_id>/v1/`, with a role from its mission and abilities that the Core works out (ADR 0021). Non-Core participants serve a minimum subset |
| Q5 | Multi-hop | The Core builds the participant graph from beacons and passes values on, below the tree (ADR 0019) |
| Q6 | What a link exposes | Capacity only: throughput and latency, with loss counted in, and last heard (ADR 0019 row 24). Never the bearer |
| Q7 | State or messages | Topics carry state only. Commanding a peer is a client API call under the peer's authority |
| Q8 | Behavior commands a peer | Writes a typed request key. The tasking component calls the API and reports status as keys |
| Q9 | A declared command | A startable mission with a typed signature: input ports in, `expected<outputs, error>` out |
| Q10 | v1 scope | Docs and seams only. Components come in a Team milestone |

## Rules

- Peer data reaches nodes only through ports. No peer API on `TickContext`.
- Demand is per loaded mission (and its fallback), never per ticked node. Unsubscribed topics go last, in room that is left (ADR 0019 row 20). First they were not to be sent at all.
- A source filter names a peer. The Core applies it before it sends, on any link.
- Each topic declares its weight and max age. The Core picks the link (ADR 0019).
- Staleness decides what a port reads, not what the mesh keeps (ADR 0019 row 15). Instance count is capped (R15).
- Fusing duplicates (two peers see one contact) is domain logic, not Core.

## Types

- Containers are built in and parametric: `optional<T>`, `list<T>`, `set<T>`, `map<K,V>`, `expected<T,E>`. Plugins register only named structs and enums.
- `set` and `map` keys are scalars: string, integer, enum, id.
- `E` is an enum or struct, never a free string.
- New primitives: `id` (UUID), `time` (wall time, distinct from duration).
- `optional<T>` replaces R4's optional port kind.
- A struct field can be marked as the instance key.
- Struct and enum names are namespaced and versioned, so two Cores agree on identity (X4).

## Takeover between agents

The adoption policy, offline-verified credentials and one control holder already cover this. The target arbitrates competing adopters. Open gaps:

1. "Idle" is not a state. The beacon carries control holder, holder reachable, adoption class.
2. A Core must be a principal, with a credential delegated by an operator.
3. The mission must exist on the target, or be uploaded, and pass the target's catalog check.
4. The original operator regains control by request or rank override.

Need-to-know: relays see every packet, so it needs payload encryption to an audience. Design it with the authority milestone.

## v1 changes

| # | Change | Where |
| --- | --- | --- |
| 1 | `vehicle_id` becomes `participant_id`. Identity gained `kind`, which ADR 0021 replaced by the role in the mission | ICD, glossary, identity profile |
| 2 | New terms | Glossary |
| 3 | Reserve `team/**`, `StartMission` arguments, Core principals with a delegation chain | ICD |
| 4 | Ports-only and state-only rules | Architecture |
| 5 | Design every type kind. Implement `optional`, `id`, `time` in v1 | X1, WP2 |
| 6 | Port API leaves room for collection ports and binding filters | X1, WP3 |
| 7 | Slots carry an origin: the ID of the participant the value came from, or none for this one, so a Core without an ID (headless) needs none. The R10 mailbox keys on key, source, instance, once a second source can write | R4, R10, WP5, WP8 |
| 8 | Compose and the sim vehicle run several Cores | WP1, WP9 |
| 9 | Reserve a `core_team` library | Repository layout |

**Team milestone, later:** beacon, peers and graph keys, topic sharing, demand-driven subscriptions, tasking component, standard team actions, mission parameters, need-to-know.

## Alternatives kept open

| Alternative | Why not now |
| --- | --- |
| Merged keys, CRDT-style | Can be layered on single-owner later |
| Single-value binding with a pick policy | A selector node covers it |
| Message topics, delivered once | Puts delivery state in the tick and lets publishers bypass authority |
| Tree-only, per-project plugins | No interop between Cores |

## Revisit when

- A coordination pattern cannot be expressed as owned state plus acknowledgments.
- Capacity metrics prove too coarse for topic budgets.
- Need-to-know is required before the authority milestone.
