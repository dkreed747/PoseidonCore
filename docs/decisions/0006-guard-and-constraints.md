# ADR 0006: Constraints are conditions in a guard tree, their data is keys

Dec 15, 2026 · @Devon Reed · status: proposed, calls marked **D** made by Devon on decision cards, the rest are defaults open to veto

Replaces the `PlatformReady` guard that missions add themselves. Folds in the frontseat and backseat model.

```mermaid
flowchart LR
  sup["Supervisor"] -->|"sets"| keys["constraints.* keys<br/>read-only, typed"]
  sup -->|"sets"| guard["Guard tree<br/>conditions only"]
  keys --> guard
  keys -->|"any behavior may bind"| mission["Mission tree"]
  guard -->|"clear"| mission
  guard -->|"breach"| fb["Fallback tree"]
  mission --> out["Outputs"] --> platform["Platform: keeps the last word"]
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Where constraints are enforced | **D** A separate tree the Core ticks before the mission, every tick. A breach is a fault that names the condition and flies the fallback |
| 2 | Who sets it | **D** A supervisor (ADR 0003). A mission and its live edits cannot touch it |
| 3 | Extensible | **D** A constraint is an ordinary `Condition` from any plugin. No fifth plugin kind |
| 4 | Behaviors read constraints | **D** Constraint data lives in a read-only `constraints` scope. The guard and any behavior bind to the same key, so obstacle avoidance plans around the fence the guard enforces |
| 5 | Standard types | A constraints profile in Forge beside the platform profile: `Area` (keep-in, keep-out), depth band, time limit, energy reserve. Standard conditions in `plugins/standard` |
| 6 | `PlatformReady` | Leaves `plugins/behaviors`. The platform's plugin supplies its own readiness condition, and the deployment puts it in the guard |
| 7 | `max_seconds` | Becomes a time limit in the guard |
| 8 | Guard while idle or in the fallback | Ticked always. A breach during the fallback is reported and changes nothing: the fallback is already the safe action |
| 9 | Nodes allowed | Conditions and composites. No actions, so the guard never writes a command |
| 10 | Storage | A saved tree like any other (ADR 0005), named in the platform file or set over the API. Survives a restart |

## The platform still decides

- The platform may ignore setpoints at any time and enforces its own limits. The guard is what the autonomy side promises on top.
- A stop is taken from anyone (ADR 0003).

## Seam kept, not built

A limiter stage between the tree and the outputs that clamps a command instead of vetoing the mission (slow down near a fence). Build it when a mission needs it.

## Multi-agent

- A constraint key can be shared as a team topic, so a peer avoids this vehicle's fence.
- Delegating to an agent or a peer Core is bounded by the same guard: it holds control, not the guard.

## Contract changes

Triton: `guard/set`, `constraints/set`, cause `GUARD` on `MissionChanged`. Platform file: `guard:`.

## Revisit when

- Guards need different responses per breach (surface against return home).
