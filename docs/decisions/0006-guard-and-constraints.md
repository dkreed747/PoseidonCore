# ADR 0006: A constraint is a condition with a setting, the supervisor's list is the guard

Dec 21, 2026 · @Devon Reed · status: accepted Dec 21 with PR 142. Calls marked **D** were made by Devon in the design review (#111), the rest were defaults Devon let stand

Replaces the Dec 15 version: a hand-built guard tree over `constraints.*` keys. Nothing tied a
fence to the condition that enforced it, and nothing could ask "do all constraints hold?".
Folds in the frontseat and backseat model.

```mermaid
flowchart LR
  sup["Supervisor"] -->|"adds, removes, flags"| list["Constraint list<br/>named conditions"]
  author["Mission author"] -->|"constraint: true"| marked["Marked conditions<br/>in the mission tree"]
  list -->|"every tick"| core["Core checks them<br/>before the trees"]
  marked -->|"every tick, while the mission runs"| core
  list --> keys["Read-only keys<br/>value, holds, list per type"]
  keys -->|"any node may bind"| mission["Mission tree"]
  keys --> fb["Fallback tree"]
  core -->|"breach the mission does not handle"| fb
  mission --> out["Outputs"] --> platform["Platform: keeps the last word"]
```

```yaml
constraints:                      # the supervisor's list, in the platform file or over the API
  - name: survey_box
    type: uuv.InsideArea          # any Condition, written as in a tree
    ports: {area: {...}, position: $nav.position}
    mission_may_handle: true
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | What a constraint is | **D** Any `Condition` with the `constraint` setting on, a setting like memory on a Sequence. Its typed inputs are the constraint's data. No guard tree, no kind to declare, no fifth plugin kind |
| 2 | Where one lives | **D** In the supervisor's list, a flat list of named conditions, or marked in a mission tree |
| 3 | The supervisor's list | **D** Only a supervisor changes it (ADR 0003). The Core checks every entry every tick, knowing nothing of the domain. A mission and its live edits cannot touch it |
| 4 | Marked in a mission tree | **D** Checked every tick while that mission runs, wherever its branch is, and still ticked in place. It ends with the mission |
| 5 | Breach | **D** Instant failure unless the supervisor flags the entry `mission_may_handle`. A flagged entry still fails the mission unless the mission tree reads it as a condition |
| 6 | Response | **D** A breach is a fault that names the constraint and flies the one fallback tree. The fallback reads the same keys, so it can surface for one breach and return home for another |
| 7 | Behaviors read constraints | **D** Read-only keys for the supervisor's list: by name, and one list per type. Avoidance binds the list of `uuv.Area` and so sees a fence added mid-mission. A survey binds its own box |
| 8 | Where types and conditions live | **D** In the domain, not Forge (#90). `plugins/uuv`: `uuv.Area` (area or volume, keep-in or keep-out), depth band, energy reserve and their conditions. `plugins/standard`: time limit. The conditions as built: ADR 0016, row 28 |
| 9 | Keys | `constraints.<name>.<port>` for each port an entry gives a value, `constraints.<name>.holds` a bool the Core writes, `constraints.<type>` the list. A mission's marked conditions publish nothing |
| 10 | Check cannot run | A stale or unset input counts as a breach |
| 11 | Mission takes one over | Decided when the mission compiles: the tree binds `holds` of a flagged entry. The start reply lists what the mission took over. An unknown name fails the compile |
| 12 | Idle and fallback | The list is checked always. A breach during the fallback is reported and changes nothing: the fallback is already the safe action |
| 13 | `PlatformReady`, `max_seconds` | Leave `plugins/behaviors` and the mission. The platform's plugin supplies a readiness condition, the deployment lists it. `max_seconds` becomes a time limit entry |
| 14 | Storage | The list lives in the state folder and survives a restart. The platform file seeds it, the API changes it |

## Two fences

A handled constraint is only handled while the branch that reads it is ticked. Pair it with a
second entry that is instant failure: an inner fence the mission steers by, an outer fence the
Core enforces.

## The platform still decides

- The platform may ignore setpoints at any time and enforces its own limits. The list is what the autonomy side promises on top.
- A stop is taken from anyone (ADR 0003).

## Seam kept, not built

A limiter stage between the tree and the outputs that clamps a command instead of failing the mission (#55).

## Multi-agent

- A constraint key can be shared as a team topic, so a peer avoids this vehicle's fence.
- Delegating to an agent or a peer Core is bounded by the same list.

## Contract changes

Triton: `constraints/set`, `constraints/remove`, cause `CONSTRAINT` on `MissionChanged` (was `GUARD`). No `guard/set`. Platform file: `constraints:`. Mission file: `constraint:` on a condition.

## Revisit when

- A guard-level rule spans two constraints (depth band holds or the vehicle is surfaced) and does not fit inside one condition.
- Two breaches at once need an order the fallback tree cannot express.
