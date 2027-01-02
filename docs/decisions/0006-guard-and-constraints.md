# ADR 0006: Conditions make a mission smart, the platform keeps it safe

Dec 23, 2026 · status: accepted. Calls marked **D** are the maintainer's

Third version. The first two planned limits that the Core itself enforces. This one leaves
them out, and says what we tried and when they should come back.

```mermaid
flowchart LR
  data["Data<br/>a depth band, a reserve, a fence"] --> cond["Condition<br/>checks it every tick"]
  data --> beh["Behavior<br/>may plan with it"]
  cond --> main["Main tree<br/>picks another branch, or fails"]
  beh --> main
  main -->|"fails"| fb["Fallback tree<br/>optional, for what nobody planned"]
  main --> out["Commands"]
  fb --> out
  out --> platform["Platform<br/>tight control loops, hard limits,<br/>takes over at any time"]
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Who keeps the vehicle safe | **D** The platform below Poseidon. It knows the vehicle, runs the tight control loops, enforces the hard limits, may take over at any time and has a stop that always works. A platform without a fence of its own has none, unless its Io adds one |
| 2 | What a condition or a constraint is | **D** A tool for smarter missions, never a safety guarantee. It holds only while the tree asks it, and what follows is what the tree says |
| 3 | What is planned for | **D** It goes in the main tree. A low battery is a condition with a branch of its own, such as going home |
| 4 | The fallback tree | **D** Simple, and for a disaster that nobody planned for. Optional: today the platform file leaves it out, for all its missions alike. A single mission cannot say that it flies without one |
| 5 | A list of limits that the Core enforces | **D** None: not over the API, not in the platform file |
| 6 | A limit as data | A typed value like any other, `uuv.DepthBand` for one, and `marine.GeoCircle` for a fence. A tree with an input gives one value to several nodes: a condition that checks it and a behavior that plans with it. `demo/guide/fence.yaml` is a mission with one |
| 7 | Where such types and conditions live | In the domain and its plugins, not in Forge or the Core (ADR 0016, row 28) |
| 8 | An input that is stale or unset | A condition that requires it fails, with a fault, or without one where the value is another robot's. One that takes it as optional decides by itself |
| 9 | `PlatformReady`, `max_seconds` | Stay where they are: a condition in `plugins/behaviors`, and a setting of the Core |

## How we got here

| When | Plan | What we learned |
| --- | --- | --- |
| Dec 15 | A guard tree beside the mission, over `constraints.*` keys | Nothing tied a fence to the condition that enforced it, and nothing could ask "do all constraints hold?" |
| Dec 21 | A constraint is any `Condition` with a setting. A supervisor's list, checked by the Core every tick and changed over the API, each with keys that a mission can read and may take over | A design of eight PRs. Its hard part, conditions that the engine asks beside the tree, was built as a prototype and worked. But a limit then needed authority, storage, keys, a wire change and a rule for who handles a breach, before one mission had asked for it |
| Dec 23 | The same check over a short list in the platform file, that nobody changes in flight | Estimated at one PR, and never built. Still the wrong owner: the Core sees the vehicle ten times a second through telemetry, and only asks for a command. It cannot promise what the platform may not follow, and a second fence there reads like a guarantee |
| Dec 23 | This version | |

The prototype also showed two things that are true without limits. A restarted Core flew before its
platform had said anything (#70), and the last command of a failed mission goes on until it is too
old (#389).

## Revisit when

- A real vehicle needs a limit that its platform cannot hold, and that must stand over every mission.
  Start from the short list in the platform file.
- Several missions repeat the same conditions, and one of them was forgotten.
- A mission needs a command clamped near a limit instead of another branch (#55).
