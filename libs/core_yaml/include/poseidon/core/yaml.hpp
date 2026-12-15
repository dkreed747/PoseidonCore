#pragma once

#include <expected>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/io.hpp"

namespace poseidon {

// A mission file. Text in and text out: the caller keeps it in a file, a database or a message.
//
//   poseidon: 1                # file format version
//   tree: survey
//   blackboard: { leg: int }   # private keys: bool, int, float, string or vec
//   root:
//     type: Sequence
//     ports: { memory: false }
//     children:
//       - type: GoTo
//         ports: { target: [10, 0, 5], speed: $cruise, note: "$$5 a leg", done: ~ }
//
// A port value is a literal, a `$key` reference, or `~` for unbound. A string that starts with
// `$$` is the literal that starts with `$`. Quote a string that reads as a number or a bool.
//
// A subtree is the same file with a kind and an interface. Another tree uses it as a node, by
// its name, and binds its ports. Inside it, `$speed` is the port.
//
//   tree: Leg
//   kind: subtree              # or mission, which is what a file without `kind` is
//   interface:
//     inputs:  { target: vec, speed: { type: float, default: 1.5, description: "m/s" } }
//     outputs: { done: bool }
//
// A file is one document of at most 1 MiB, 10 000 nodes and 100 levels, counted after its
// aliases are followed.

// The definition, or every reason the text is not one. An error under `root` names its node by
// the id the compiler gives it (depth-first from 0), its type and its line.
std::expected<TreeDef, std::vector<std::string>> from_yaml(std::string_view text);

// from_yaml(to_yaml(def)) is def.
std::string to_yaml(const TreeDef& def);

// A platform file: the settings of each Io, filed under its name, as the Engine takes them.
//
//   sim: { start: [0, 0, 0], current: [0, 0.3] }
//
// A setting is a literal, read as a port literal is.
using IoSettings = std::map<std::string, Settings, std::less<>>;
std::expected<IoSettings, std::vector<std::string>> io_settings_from_yaml(std::string_view text);

}  // namespace poseidon
