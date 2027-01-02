# Changelog

What each release does, and what it breaks.

## 0.9.0, Jan 2, 2027

The first release. One robot flies a mission from start to end, and robots of a team begin to share what
they know. It is for simulators and for trying Poseidon out. It has never flown a real vehicle, and comes
with no adapter for a real autopilot.

To start: [A first mission](https://dkreed747.github.io/PoseidonCore/guide/mission.html). The images are
`ghcr.io/dkreed747/poseidon-core:0.9.0`, and `ghcr.io/dkreed747/poseidon-workbench:0.9.0` to build plugins in.

### What works

| | |
| --- | --- |
| Missions | Behavior trees in YAML files, with subtrees, inputs and outputs. The Core checks a mission before it saves it, and names each node that is wrong |
| Behaviors | Go to a waypoint, drift inside an area, loiter on a circle, switch a payload on, and chase a contact until it is tagged |
| Flying | Start, follow, stop, and change a mission in flight. Each saved version stays, and can be flown again |
| When something fails | The fallback tree that the platform file names takes over. The last minute before a failure is kept to look back at, until the Core ends |
| Who commands | One operator at a time holds control. A supervisor can take it. Everybody can stop |
| Fences | A mission can turn the vehicle around once it has crossed the edge of a circle, to stay in it or out of it. It is a check in the mission, and no safety system |
| Plugins | Behaviors, conditions, vehicles and links in C++, each tested without a Core |
| Vehicles | A simulated underwater and a simulated surface vehicle in the image. An adapter for [HoloOcean](https://github.com/dkreed747/poseidoncore/blob/main/plugins/holoocean/README.md), which you build yourself. A hovering vehicle and a torpedo have flown the demo in it, a surface vessel only on a stand-in for it |
| Teams | Robots hear each other over a network or a simulated radio, and a mission reads what another robot shares, by its role. Two scouts and a chaser hunt a target in the built-in simulator |
| Operating | `poseidon` on the command line, and an API with clients in Python and C++ to copy. On the web page Poseidon C2: a map, the tree as it flies, a look back at a failure, a stop, and building a mission or opening a saved one, saving and starting it, and changing the one that flies |

### What does not work yet

| | |
| --- | --- |
| A real vehicle | There is no adapter for ArduPilot ([#533](https://github.com/dkreed747/poseidoncore/issues/533)) or another autopilot. You write your own, as a plugin |
| Avoiding things | Nothing steers around an obstacle or another robot. In the built-in simulator robots pass through each other ([#587](https://github.com/dkreed747/poseidoncore/issues/587)) |
| Proof of who commands | Whoever reaches a Core can say it is the supervisor. Use a trusted network only ([#56](https://github.com/dkreed747/poseidoncore/issues/56)) |
| The rest of Poseidon C2 | It cannot give a mission its inputs ([#601](https://github.com/dkreed747/poseidoncore/issues/601)). The command line can |
| Teams by sound | With frames of 32 bytes, as HoloOcean's modem has them unless told otherwise, a robot's role does not arrive, so a mission cannot read from it ([#611](https://github.com/dkreed747/poseidoncore/issues/611)). The sound and the hunt have not run in HoloOcean itself, only on a stand-in for it |
| Passing on for others | A robot hears of one that is out of its own reach, but gets no shared values from it ([#190](https://github.com/dkreed747/poseidoncore/issues/190)), and cannot pass a command on to it ([#191](https://github.com/dkreed747/poseidoncore/issues/191)) |
| HoloOcean on Linux | The adapter runs on Windows with Docker Desktop only ([#67](https://github.com/dkreed747/poseidoncore/issues/67)) |
| ARM computers | The images are for x86-64. The Dockerfile has what an ARM build needs, and no check builds one |

### Good to know

- **After a restart the vehicle can drive off by itself.** Within 5 minutes of a crash or a power cut the
  mission goes on, wherever the vehicle is, also on deck. `restart: idle` in the platform file makes the
  Core wait for a command. Later than that it stays idle. After three restarts in a row that
  each interrupt the mission, the fallback tree flies.
- **`poseidon stop` ends the mission. It is no emergency stop:** that is the vehicle's own.
- **An edit is not a save.** A change by `set`, `insert` or `remove` to a mission that is not flying is gone
  at the next restart of the Core. In one case an older edit comes back in its place ([#571](https://github.com/dkreed747/poseidoncore/issues/571)).
- **All robots of a team need the same release.** Frames of another version, and keys of another type, are
  dropped, and the log names them.
- Later versions may still change mission files, plugins and the API. From 1.0.0 on
  [five promises](https://github.com/dkreed747/poseidoncore/blob/main/docs/site/promises.rst) hold.
