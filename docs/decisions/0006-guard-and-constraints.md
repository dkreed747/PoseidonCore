# ADR 0006: A constraint is a value with its own check, the set of them is the guard

Dec 21, 2026 · @Devon Reed · status: proposed, calls marked **D** made by Devon in the design review (#111), the rest are defaults open to veto

Replaces the Dec 15 version: a hand-built guard tree over `constraints.*` keys. Nothing tied a
fence to the condition that enforced it, and nothing could ask "do all constraints hold?".
Folds in the frontseat and backseat model.

```mermaid
flowchart LR
  plugin["Plugin: a kind<br/>value type + check"] --> set
  sup["Supervisor"] -->|"adds, removes, flags"| set["Constraint set<br/>named instances"]
  set -->|"every tick, before the trees"| core["Core runs each check"]
  core --> keys["Read-only keys<br/>value, holds, list per kind"]
  keys -->|"any node may bind"| mission["Mission tree"]
  keys --> fb["Fallback tree"]
  core -->|"breach the mission does not handle"| fb
  mission --> out["Outputs"] --> platform["Platform: keeps the last word"]
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | What a constraint is | **D** A named instance of a kind. A kind is a value type plus its check, declared by a plugin. The check is an ordinary `Condition`. No fifth plugin kind |
| 2 | Where it is enforced | **D** No guard tree. The Core runs the check of every instance in the set, every tick, knowing nothing of the kind |
| 3 | Who sets it | **D** A supervisor (ADR 0003). A mission and its live edits cannot change the set |
| 4 | Breach | **D** Instant failure unless the supervisor flags the instance `mission may handle`. A flagged instance still fails the mission unless the mission tree reads it as a condition |
| 5 | Response | **D** A breach is a fault that names the instance and flies the one fallback tree. The fallback reads the same keys, so it can surface for one breach and return home for another |
| 6 | Behaviors read constraints | **D** Read-only keys: one per instance by name, and one list per kind. Avoidance binds the list and so sees a fence added mid-mission. A survey binds its own box |
| 7 | Where kinds live | **D** In the domain, not Forge (#90). `plugins/uuv`: `uuv.Geofence` (area or volume, keep-in or keep-out), depth band, energy reserve. `plugins/standard`: time limit |
| 8 | Declaring a kind | A `Condition` whose manifest marks one input port as the constraint value. Its other ports bind world keys, such as `$nav.position` |
| 9 | Keys | `constraints.<name>` the value, `constraints.<name>.holds` a bool the Core writes, `constraints.<kind>` the list. A tree reads `holds` with a standard condition, so the check runs once a tick |
| 10 | Check cannot run | A stale or unset input counts as a breach |
| 11 | Mission takes one over | Decided when the mission compiles: the tree binds `holds` of a flagged instance. The start reply lists what the mission took over. An unknown name fails the compile |
| 12 | Idle and fallback | Checked always. A breach during the fallback is reported and changes nothing: the fallback is already the safe action |
| 13 | `PlatformReady`, `max_seconds` | Leave `plugins/behaviors` and the mission. The platform's plugin supplies a readiness kind, the deployment adds the instance. `max_seconds` becomes a time limit instance |
| 14 | Storage | The set lives in the state folder and survives a restart. The platform file seeds it, the API changes it |

## Two fences

A handled constraint is only handled while the branch that reads it is ticked. Pair it with a
second instance that is instant failure: an inner fence the mission steers by, an outer fence the
Core enforces.

## The platform still decides

- The platform may ignore setpoints at any time and enforces its own limits. The set is what the autonomy side promises on top.
- A stop is taken from anyone (ADR 0003).

## Seam kept, not built

A limiter stage between the tree and the outputs that clamps a command instead of failing the mission (#55).

## Multi-agent

- A constraint key can be shared as a team topic, so a peer avoids this vehicle's fence.
- Delegating to an agent or a peer Core is bounded by the same set.

## Contract changes

Triton: `constraints/set`, `constraints/remove`, cause `CONSTRAINT` on `MissionChanged` (was `GUARD`). No `guard/set`. Platform file: `constraints:`. Forge: the port mark of row 8.

## Revisit when

- A guard-level rule spans two constraints (depth band holds or the vehicle is surfaced) and does not fit inside one kind's check.
- Two breaches at once need an order the fallback tree cannot express.
