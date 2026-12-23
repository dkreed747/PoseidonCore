# Defaults for Devon to confirm

Calls an agent took to keep building. Each works today and none is decided. A row leaves when
Devon decides it: into an ADR as a call marked **D**, or with the change that undoes it. The ones
Devon confirmed on Dec 22, 2026 are under "Small calls" in the ADRs.

| Question | Taken | The other way |
| --- | --- | --- |
| Where a robot's links stand in the platform file | Under `links`, by name, each with its `type` | At the top beside the Ios, where a link and an Io could have one name |
| Links in a headless flight | Stay closed, and the Core says so. Such a flight mostly runs as fast as the machine can, and with `real_time` it is for the bench | Open when `real_time` is set |
| A live edit that the disk refuses | It is flown, with a fault. A restart then does not have the edited mission, and knows that (ADR 0005, row 30) | Refuse the edit, and the mission flies on as it was |
