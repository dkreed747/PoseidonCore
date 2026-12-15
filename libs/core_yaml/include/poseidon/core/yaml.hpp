#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/engine/tree.hpp"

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

// The definition, or every reason the text is not one. An error under `root` names its node by
// the id the compiler gives it (depth-first from 0), its type and its line.
std::expected<TreeDef, std::vector<std::string>> from_yaml(std::string_view text);

// from_yaml(to_yaml(def)) is def.
std::string to_yaml(const TreeDef& def);

}  // namespace poseidon
