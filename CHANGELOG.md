# Changelog

What each release does, and what it breaks.

## Unreleased: 0.9.0, planned for Dec 31, 2026

The first release. One robot flies a mission from start to end, and robots of a team begin to share what
they know. It is for simulators and for trying Poseidon out. It has never flown a real vehicle.

### What works

| | |
| --- | --- |
| Missions | Behavior trees in YAML files, with subtrees, inputs and outputs. The Core checks a mission before it saves it, and names the node that is wrong |
| Flying one | Start, follow, stop, and change a mission in flight. Each saved version stays, and can be flown again |
| When something fails | The fallback tree takes over, and the last minute before a failure is kept to look back at. A Core that is killed comes back and goes on with the leg it was on |
| Who commands | One operator at a time holds control. A supervisor can take it. Everybody can stop |
| Fences | A mission can turn the vehicle around at the edge of an area, kept in or kept out. It is a check in the mission, and no safety system |
| Plugins | Behaviors, conditions, vehicles and links in C++, each tested without a Core |
| Vehicles | A simulated underwater and a simulated surface vehicle in the image. An adapter for [HoloOcean](plugins/holoocean/README.md), which you build yourself |
| Teams | Robots hear each other over a network, a simulated radio or HoloOcean's sound. A mission reads what another robot shares, by its role. Two scouts and a chaser hunt a target in the simulator |
| Operating | `poseidon` on the command line, an API with clients in Python and C++ to copy, and the web page Poseidon C2: a map, the tree as it flies, a stop, and a look back at a failure |

### What does not work yet

| | |
| --- | --- |
| Names are not proven | Whoever reaches a Core can say it is the supervisor. Use a trusted network only ([#56](https://github.com/dkreed747/poseidoncore/issues/56)) |
| Commands from Poseidon C2 | The page stops a robot, and drafts a mission that it cannot save. To take control, save, start or edit, use the command line ([#603](https://github.com/dkreed747/poseidoncore/issues/603)) |
| Passing on for others | A robot hears of one that is out of its own reach, but gets no shared values from it ([#190](https://github.com/dkreed747/poseidoncore/issues/190)), and cannot pass a command on to it ([#191](https://github.com/dkreed747/poseidoncore/issues/191)) |
| Keeping robots apart | Nothing does. In the simulator they pass through each other ([#587](https://github.com/dkreed747/poseidoncore/issues/587)) |
| HoloOcean on Linux | The adapter runs on Windows with Docker Desktop only ([#67](https://github.com/dkreed747/poseidoncore/issues/67)) |
| Other machines | The images are for x86-64 |

### Good to know

- `poseidon stop` ends the mission. It is no emergency stop: that is the vehicle's own.
- An edit made after a restart left the Core idle is lost at the next restart, and the one before it
  comes back ([#571](https://github.com/dkreed747/poseidoncore/issues/571)). Save the mission.
- Later versions may still change mission files, plugins and the API. From 1.0.0 on they stay stable
  ([#532](https://github.com/dkreed747/poseidoncore/issues/532)).
