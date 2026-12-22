# ADR 0017: HoloOcean is a platform behind a bridge, and a second vehicle is a second Core

Dec 16, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

Picture, steps and wire: `plugins/holoocean/README.md`.

| # | Decision | Why | Instead of |
| --- | --- | --- | --- |
| 1 | A Python bridge beside HoloOcean, a C++ Io in the Core, UDP between them | HoloOcean is Python on shared memory, on the GPU machine. The Core is in a container | Python embedded in the plugin ties the Core to the GPU machine. Docker Desktop gives a container no GPU |
| 2 | One text datagram each way with the whole state | A lost one is replaced by the next, a restart needs no handshake, no new dependency | Zenoh or Protobuf: a library for eighteen fields. TCP: old setpoints queue behind a stall |
| 3 | The autopilot, the safe action when the Core is silent and the platform stop are in the bridge. The stop is typed there | They must work when the Core's process is dead, and no Core may undo a stop | A key or an API call, which go through the Core |
| 4 | One bridge for all vehicles, each datagram names its own. A vehicle has its Core's name | HoloOcean takes one client per world. A second vehicle is one line in the world file and a second Core | |
| 5 | `HoveringAUV` on its thrusters | It stops, turns on the spot and holds depth, which the behaviors ask for | `TorpedoAUV` must move to steer |
| 5a | **D** The UUV becomes a `TorpedoAUV`: `kind` in the world file. An agent's call: `HoveringAUV` stays the default until a torpedo has flown in HoloOcean (#103) | The bridge reports how its vehicle turns, and the behaviors steer by that. The torpedo's numbers are not measured yet (#169) | Replacing the one vehicle that has flown there |
| 5b | The USV is a `SurfaceVessel`, one more `kind`, on its thrusters. Its wire is the same: it reports its depth and ignores the one commanded | One bridge flies every vehicle of a world, whatever its Core is told about depth (#104) | HoloOcean's own controller for it, which goes to a point: the behaviors steer by heading and speed |
| 6 | The bridge asks HoloOcean for a stronger current than the one set | Its current pushes far less than its damping holds: 0.004 m/s of drift in a current of 0.27 m/s | Moving the vehicle, which goes around the physics |
| 7 | The adapter waits up to 2 s for the platform before it lets the Core start | After a restart the fallback tree flew at once, found no telemetry and failed | Waiting in the Core, the right place, for every Io (#70) |
| 8 | The CLI's compose service does not depend on the Core's | `run` replaced a flying Core when `PLATFORM` was not set the same | `--no-deps` in every command |
| 9 | `--profile team` starts a second Core as a second service in the one compose file | One network, one CLI. `up` alone is unchanged | A compose project per Core: the Cores could not reach each other later |
| 10 | The second Core connects to the first over Zenoh, and clients reach it through the first | No port of its own, no list of Cores in the client's file. With the first Core down, no client reaches the second (#105) | A Zenoh router: another container |
| 11 | Each Core has a fallback tree with its own home | Both would come home to one point | One file: a fallback tree takes no arguments yet (#31) |
