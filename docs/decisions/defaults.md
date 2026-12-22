# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it. The ones
Devon confirmed on Dec 22, 2026 are under "Small calls" in the ADRs.

| Question | Taken | The other way |
| --- | --- | --- |
| Where a robot's links stand in the platform file | Under `links`, by name, each with its `type` | At the top beside the Ios, where a link and an Io could have one name |
| Links in a headless flight | Stay closed, and the Core says so. Such a flight mostly runs as fast as the machine can, and with `real_time` it is for the bench | Open when `real_time` is set |
| A branch that preempts writes a command that the node it preempts still has | It takes the command over, and that node is stopped in the same tick (ADR 0009, row 10f). So "battery low, drive home" flies | Refused like any second writer: the branch fails, or starts to drive a tick later |
| A child of a `Parallel` ends in the tick in which another first writes its command | Refused in that tick, taken from the next one on, whichever child is listed first | Taken at once, but only by a child listed after the one that ends |
