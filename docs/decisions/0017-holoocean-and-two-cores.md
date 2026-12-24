# ADR 0017: HoloOcean is a platform behind a bridge, and a second vehicle is a second Core

Dec 16, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

Picture, steps and wire: `plugins/holoocean/README.md`.

| # | Decision | Why | Instead of |
| --- | --- | --- | --- |
| 1 | A Python bridge beside HoloOcean, a C++ Io in the Core, UDP between them | HoloOcean is Python on shared memory, on the GPU machine. The Core is in a container | Python embedded in the plugin ties the Core to the GPU machine. Docker Desktop gives a container no GPU |
| 2 | One text datagram each way with the whole state | A lost one is replaced by the next, a restart needs no handshake, no new dependency | Zenoh or Protobuf: a library for a line of numbers. TCP: old setpoints queue behind a stall |
| 3 | The autopilot, the safe action when the Core is silent and the platform stop are in the bridge. The stop is typed there | They must work when the Core's process is dead, and no Core may undo a stop | A key or an API call, which go through the Core |
| 4 | One bridge for all vehicles, each datagram names its own. A vehicle has its Core's name | HoloOcean takes one client per world. A second vehicle is one line in the world file and a second Core | |
| 5 | `HoveringAUV` on its thrusters | It stops, turns on the spot and holds depth, which the behaviors ask for | `TorpedoAUV` must move to steer |
| 5a | **D** The UUV becomes a `TorpedoAUV`: `kind` in the world file. An agent's call: `HoveringAUV` stays the default until a torpedo has flown in HoloOcean (#103) | The bridge reports how its vehicle turns, and the behaviors steer by that. The torpedo's numbers are fitted to what was measured in HoloOcean (#169). Its slowest speed was first guessed at 0.7 m/s: there the measured fins are too weak to hold it down against row 5b's lift, so it is 1 m/s | Replacing the one vehicle that has flown there |
| 5b | **D** A torpedo is a little lighter than water. For a stop, silence or a flat battery its propeller stops, and it floats up until its antenna mast is out. To stay under water it keeps moving | Surfacing needs no power and no working autopilot. The bridge adds the buoyancy through the current of row 6, because HoloOcean's cannot be set | Driving up first, or staying down |
| 5c | The USV is a `SurfaceVessel`, one more `kind`, on its thrusters. The adapter is built a second time without depth, for the Core that loads the surface plugins, and commands `-` for it. The bridge refuses a Core whose plugins do not fit the vehicle, and says which line of the platform file to change | At first the bridge ignored the commanded depth. Then a Core with the underwater plugins would wait for ever for a dive that a vessel cannot make (#104) | HoloOcean's own controller for it, which goes to a point: the behaviors steer by yaw and speed |
| 6 | The bridge asks HoloOcean for a stronger current than the one set | Its current pushes far less than its damping holds: 0.004 m/s of drift in a current of 0.27 m/s | Moving the vehicle, which goes around the physics |
| 7 | The adapter does not wait for the platform. The Core does: ADR 0014, row 20b | After a restart the fallback tree flew at once, found no telemetry and failed. The adapter first waited itself, up to 2 s, until the Core could do it for every Io (#70) | A wait in each Io |
| 8 | The CLI's compose service does not depend on the Core's | `run` replaced a flying Core when `PLATFORM` was not set the same | `--no-deps` in every command |
| 9 | `--profile team` starts a second Core as a second service in the one compose file | One network, one CLI. `up` alone is unchanged | A compose project per Core: the Cores could not reach each other later |
| 10 | **D** Every Core has its own Zenoh router. Cores that share a machine may share one | Two vehicles at sea cannot depend on each other to be reached (#105) | The second Core behind the first: with the first down, no client reached the second |
| 11 | The router is the Core's own session, `mode: "router"` in `core.json5`. The compose file gives co-located Cores one each too | No extra part, and no hop where a stalled client could block the Core. Zenoh lets any session be a router. A client sees no difference from `peer` today: it matters once Cores are linked (#50) | `zenohd` beside each Core: another container to run and watch |
| 12 | The client of a team is a Zenoh peer with one endpoint per Core, in `team.json5`. `client.json5` stays the client of one | A session in client mode connects to one endpoint only. The session opens once each endpoint has been tried, so one out of reach costs `open_timeout`, 2 s here and 10 s by default. 1 s loses a Core with 200 ms of delay each way | Scouting: multicast does not cross every network, and a Core nobody listed would answer |
| 13 | With several Cores listed, a command without `--core` is refused, also when one answers. With `--core` it asks for up to 5 s until that one answers | A stop meant for a robot out of reach must not stop another. A slow link connects after the others have answered | Take the only one that answers |
| 14 | The routers are not linked | No coordination yet. Linking them is the Team milestone's (#50) | |
| 15 | Each Core has a fallback tree with its own home | Both would come home to one point | One file: a fallback tree takes no arguments yet (#31) |
| 16 | The target is a `SurfaceVessel` in HoloOcean's world, which the bridge steers with the vessel's own autopilot. `target` in the world file sets it (#170) | One vessel for every Core of the world, that shows in the window and turns as a vessel does. Its place needs no shared clock | The simulator's track, worked out in each adapter: nothing to see in the ocean, and only as alike as the computers' clocks |
| 17 | The bridge measures the range and reports the target only to a vehicle whose `detector_range` it is in, a setting in the world file | The bridge stands in for all that HoloOcean has no sensor for, as with the battery and the radio | `detector_range` in the Core's platform file, as for the simulator: then the adapter is told of a target that its vehicle does not see |
| 18 | The sound modem is in the bridge, over HoloOcean's `AcousticBeaconSensor`. `modem` in the world file sets it for every vehicle, and the link plugin answers when the bridge says that it is its turn (#189) | One place has the frame, the rate, the range and the order of the turns, so two Cores cannot disagree. The turns go by the world's time, which may run slower than the Cores' clock. No Core can break the modem's limits | Settings in each platform file and turns by each Core's clock, as the simulated link has them: every Core needs the same five numbers and a turn of its own |
| 19 | A frame goes to the vehicles in range one after the other, within one turn | Measured in HoloOcean: two messages at once are both lost, and a beacon that still sends drops the next (#169). Whether one message can go to several was not measured. The price is a longer turn: 4.3 s for three vehicles, not 3.5 s | One message to all, if HoloOcean can (#586) |
| 20 | A vehicle out of `range` is sent nothing | The bridge knows where each vehicle is. What a beacon does after a message that never arrives was not measured, and it may stay busy | The sensor's own `MaxDistance` |

## Small calls, confirmed by Devon on Dec 22, 2026

**D**, each one.

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | The HoloOcean bridge's JSON | `"start": [north, east, depth]` stays a list: the bridge is Python and reads no Forge type | A second reader of type descriptions for one field |
