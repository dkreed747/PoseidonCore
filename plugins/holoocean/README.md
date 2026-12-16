# HoloOcean adapter

Flies a [HoloOcean](https://github.com/byu-holoocean/HoloOcean) vehicle with the same missions as
the simulator and the hardware. HoloOcean is driven from Python on a machine with a GPU, and the
Core is C++ in a container. So the adapter is two halves with UDP between them.

```mermaid
flowchart LR
  subgraph c0["Container: Core auv1"]
    t0["Tree"] <--> io0["Io holoocean<br/>vehicle: auv0"]
  end
  subgraph host["The machine with the GPU"]
    subgraph bridge["bridge.py"]
      p0["Platform of auv0<br/>autopilot, battery, payload"]
      p1["Platform of auv1"]
    end
    p0 <-->|"thrusters / sensors"| ocean["HoloOcean<br/>one world"]
    p1 <--> ocean
  end
  io0 <-->|"setpoints / telemetry"| p0
  c1["Container: Core auv2<br/>vehicle: auv1"] <--> p1
```

## Fly it

| Step | Where | Command |
| --- | --- | --- |
| 1. Install HoloOcean 2.4.1 and its `Ocean` package, by its own instructions | GPU machine | |
| 2. Start the world. `--headless` opens no window | GPU machine, with HoloOcean's Python | `python plugins/holoocean/bridge/bridge.py plugins/holoocean/bridge/world.json` |
| 3. Build the plugin in the Poseidon Plugins container, and mount it | Repository root | `cmake -S plugins/holoocean -B build/holoocean -G Ninja && cmake --build build/holoocean && cp build/holoocean/*.so deploy/plugins/` |
| 4. Serve a Core on it | Repository root | `PLATFORM=holoocean.yaml docker compose -f deploy/compose.yaml up` |
| 5. Start a mission | Repository root | `docker compose -f deploy/compose.yaml run --rm poseidon start <tree> --watch` |

A Core flying HoloOcean must be served, as in step 4. `poseidon-core <mission> <track>` counts
ticks instead of seconds and would be done before the vehicle has moved.

## Settings

Of the Io, in the platform file: `holoocean: { vehicle: auv0 }`.

| Setting | Default | |
| --- | --- | --- |
| `host` | `host.docker.internal` | Where the bridge runs. The default is the machine outside the container |
| `port` | 7500 | The bridge's UDP port |
| `vehicle` | `auv0` | The vehicle this Core drives. A second vehicle is a second Core |

Of the world, in the bridge's JSON file. Positions are `[north, east, depth]`, as in the profile.

| Setting | |
| --- | --- |
| `world` | A world of HoloOcean's `Ocean` package, such as `OpenWater` |
| `port` | The UDP port. The bridge listens on this machine only |
| `origin` | HoloOcean's `[x, y]` of the local frame's zero. HoloOcean's x is north |
| `current` | Ocean current `[north, east]`, m/s |
| `vehicles` | By name: `start` and `heading`, and any of the simulator's `battery`, `battery_wh`, `hotel_w`, `payload_w`, `propulsion_w` and `stop_at`, which mean the same. All but `start` are optional |

## The platform below the Core

`bridge/vehicle.py` is what a real vehicle's frontseat would be. It has the last word:

- It turns heading, speed and depth into the thrust of HoloOcean's `HoveringAUV`, at most 2 m/s.
- No word from the Core for 1 s: it stops, surfaces and turns the payload off. It follows again
  when the Core is back.
- A flat battery, or the operator's stop at `stop_at`: the same, and `autopilot.engaged` is false
  for good.
- A vehicle follows one Core. Another that names the same vehicle is ignored until the first has
  been silent for 1 s.

## The wire

One datagram each way, text, fields separated by spaces. Each carries the whole state, so a lost
one is replaced by the next, and either half can restart at any time.

| | Fields | When |
| --- | --- | --- |
| Core to bridge | vehicle, heading, speed, depth, payload `0` or `1`. `nan` is not commanded | Every tick |
| Bridge to Core | north, east, depth, heading, speed, engaged, battery, payload, connected | Every tick of the world, 30 Hz |

HoloOcean has no battery or radio. The bridge computes the battery as the simulator does, and
reports `comms.connected` within 1 m of the surface.

HoloOcean 2.4.1 damps a vehicle toward standing still over the ground, about a hundred times more
strongly than its current pushes, so a stopped vehicle hardly drifts. The bridge asks HoloOcean
for a stronger current, chosen every tick so that the vehicle drifts at the one in the world file.
