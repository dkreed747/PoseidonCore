# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it. The ones
Devon confirmed on Dec 22, 2026 are under "Small calls" in the ADRs.

| Question | Taken | The other way |
| --- | --- | --- |
| Where a robot's links stand in the platform file | Under `links`, by name, each with its `type` | At the top beside the Ios, where a link and an Io could have one name |
| A `$key` as a start's argument, such as `center=$nav.position` | Refused: an argument is a value. A key is read again at each tick, so "here" would move with the vehicle | Taken, as a node that uses a subtree may |
| A start of the mission that already flies, with other arguments | Refused as busy: stop it first | It answers "already running", or flies again with the new ones |
| Links in a headless flight | Stay closed, and the Core says so. Such a flight mostly runs as fast as the machine can, and with `real_time` it is for the bench | Open when `real_time` is set |
| An earlier branch starts to drive while a later one still drives, such as "battery low, drive home" before a survey | The earlier branch gets the command. If it runs on, the survey is stopped in the same tick (ADR 0009, row 10e) | It is refused like any second writer: it fails, or drives a tick later |
| One child of a `Parallel` ends, and in that same tick another gives the same command for the first time | The other child fails, whichever is listed first. One tick later it may drive | It may drive at once, but only if it is listed after the one that ended |
