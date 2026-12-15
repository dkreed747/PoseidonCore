# ADR 0001: Actions stay in-process plugins

Nov 18, 2026 · @Devon Reed · status: accepted

## Context

The architecture planned to move actions out of the Core into separate containers as the first milestone after the MVP. The action contract, `on_start`, `on_tick` and `on_stop`, was shaped to mirror a remote Start, read status and Cancel protocol.

The design review found that the mapping does not hold (finding R3 in `design-review-findings.md`):

- A remote action is started and cancelled, never ticked. A command key is cleared every tick and must be rewritten to stay in force, so a remote action has no way to hold a setpoint.
- A remote action receives its input values once, at Start. An in-process action reads live ports every tick. One contract would carry two port semantics.
- Cancel is asynchronous, which adds a "stopping" state that the in-process contract does not have.

Making the mapping work means designing a streamed-output message, a staleness rule for it, and a stop protocol, and then constraining the in-process contract to match.

## Decision

Actions, conditions and decorators remain in-process plugins indefinitely. Remote actions are no longer a scheduled milestone. They are kept as an option to design if a concrete need appears.

## Consequences

**Accepted risk**

- A plugin that crashes takes the Core down. A plugin that blocks stalls the tick. This was an MVP cost and is now a standing one.
- The compensating controls are the tick watchdog (R5), the crash-loop guard (R6), the single-node harness and the sanitizer presets. R5 and R6 are still under review.

**What changes in the documents**

- Roadmap: "Action hosts" leaves the milestone sequence and moves to an unscheduled list. The later milestones move up one.
- "Why C++ only": the claim that other languages need no SDK because a host only has to speak Zenoh is withdrawn. A behavior is written in C++.
- Poseidon's Forge: the planned C++ action host library is dropped.
- "Post-MVP designs already settled": the action hosts section becomes a pointer to this record.
- The action contract keeps its three callbacks. It is no longer required to mirror a remote protocol.
- Zenoh API ICD: the `action/**` key subtree stays reserved. It costs nothing.
- Plugin binary compatibility (X5) becomes a permanent concern, since the shared-library boundary is the only way to extend behavior.

**What still works without remote actions**

- An action that needs another process, another language or a heavy dependency can own a thread and talk to that process itself. That is a choice inside one plugin and needs no framework support.
- A Poseidon Agent is a client of the API and is unaffected.

## Alternative kept open

Remote actions over Zenoh. Before any work starts, R3 must be answered. The three candidate answers were:

1. The proxy node rewrites the remote action's latest outputs into command keys each tick, with a staleness limit.
2. Remote actions command the platform directly, outside the output stage.
3. Remote actions are limited to work that does not move the vehicle.

None was chosen.

## When to revisit

- A behavior must be written in a language other than C++ and the thread-and-own-IPC route is not good enough.
- A behavior's dependencies cannot share the Core's process.
- A plugin from a source that is not trusted needs to run.
- Plugin crashes turn out to be frequent in practice.
