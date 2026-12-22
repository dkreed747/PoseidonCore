# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it. The ones
Devon confirmed on Dec 22, 2026 are under "Small calls" in the ADRs.

| Question | Taken | The other way |
| --- | --- | --- |
| Where a robot's links stand in the platform file | Under `links`, by name, each with its `type` | At the top beside the Ios, where a link and an Io could have one name |
| Links in a headless flight | Stay closed, and the Core says so. Such a flight mostly runs as fast as the machine can, and with `real_time` it is for the bench | Open when `real_time` is set |
| A fallback tree with a `role` of its own | The robot has that role while it flies | None, whatever the tree says: ADR 0021 row 5 drops the mission's role, and this one could go too |
| What a `role` may be | 1 to 64 letters, digits, `_` and `-`, as a tree's name, so it can stand inside a key | Any text |
| Whose `role` counts | That of the tree that was started. A tree used as a node adds none | A subtree with a `role` is refused |
