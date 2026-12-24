#pragma once

#include <cstddef>
#include <expected>
#include <map>
#include <optional>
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
//   blackboard: { leg: int, home: example.Point }   # private keys, each with its type
//   root:
//     type: Sequence
//     ports: { memory: false }
//     children:
//       - type: GoTo
//         id: 4
//         ports: { target: { x: 10, y: 5 }, speed: $cruise, note: "$$5 a leg", done: ~ }
//
// An `id` names the node for good, in an edit, an event or an error, wherever the node is moved to.
// It is a whole number from 1 that no other node of the file has. Leave it out of a node you write:
// the node gets the next one, and `library/save` writes it in.
//
// `role: scout`, beside `tree`, says what the robot is to its team. `fallback: none`, in the same
// place, says that no fallback tree follows when the mission fails.
//
// A port value is a literal, a `$key` reference, or `~` for unbound. A string that starts with
// `$$` is the literal that starts with `$`. Quote a string that reads as a number or a bool. A
// whole number is decimal: `010` is ten, and `0x10` is no number.
//
// A literal is written as the port's type reads it:
//   a struct       { x: 10, y: 5 }           any order. A field left out takes the default its
//                                            type gives it, not the port's: a literal replaces
//                                            a port's default whole
//   a list         [1, 2.5], or [{ x: 1 }, { x: 2 }] for a list of structs
//   an enum        Survey                    its symbol
//   a duration     90s                       a whole count and ns, us, ms, s, min or h
//   a time         2026-12-16T05:19:17Z      UTC, with up to nine decimals of a second
//   an id          123e4567-e89b-12d3-a456-426614174000
//   nothing        ~                         inside a list or a map, for an optional
//
// The catalog has each port's type.
//
// A type is named bool, int, float, string, id, time, duration, optional<T>, list<T>, or by the
// `namespace.Name` of a struct or enum that a plugin declares.
//
// Any tree can be a node of another one, by its name, or by `Leg@3fa9c2` for one saved revision of
// it. One with an interface is a subtree: whoever uses it binds its ports, and inside it `$speed`
// is the port. A start and a headless run give its inputs their values in the same way. The
// fallback tree gets none, so there each input needs a default or an optional type. A headless run
// and the fallback tree have no revisions, and use bare names.
//
//   tree: Leg
//   interface:
//     inputs:  { target: example.Point, speed: { type: float, default: 1.5, description: "m/s" } }
//     outputs: { done: bool }
//
// A file is one document of at most 1 MiB, 10 000 nodes and 100 levels, counted after its
// aliases are followed.
inline constexpr std::size_t kMaxText = 1U << 20U;  // bytes

// The definition, or every reason the text is not one. An error under `root` names its node by
// its type and its line. Every node of the definition has an id. `types` is the
// registry's: without it a file can name no struct or enum. A literal is held as written, and
// compile holds it to its port's type. `most` is the bytes it may have, if fewer than kMaxText.
std::expected<TreeDef, std::vector<std::string>> from_yaml(std::string_view text,
                                                           const TypeTable& types = {},
                                                           std::size_t most = kMaxText);

// The name after `tree:` in a text that from_yaml refuses, or nothing if that cannot be read
// either.
std::string name_from_yaml(std::string_view text);

// from_yaml(to_yaml(def), types) is def, but for an id, a time or a duration, which come back as
// their text until compile reads them. What expand made is written with a path as each id, for
// people to read: from_yaml refuses it.
std::string to_yaml(const TreeDef& def);
std::string to_yaml(const Value& value);
std::expected<Value, std::string> value_from_yaml(std::string_view text);

// What one port is bound to, as a file writes it: `{ x: 10, y: 5 }`, `90s`, `$key`, `~`,
// and `$$text` for the string `$text`. A literal is held as written. For a client that takes a
// value in words, so that it reads as a file does.
std::expected<Binding, std::string> binding_from_yaml(std::string_view text);

// One word of a start, `input=value`, with the value as binding_from_yaml reads it. It is never a
// `$key`. With `~` there is no value, and the input takes its default.
struct Argument {
  std::string input;
  std::optional<Value> value;
};
std::expected<Argument, std::string> argument_from_yaml(std::string_view word);

// A platform file: the settings of each Io, filed under its name, as the Engine takes them.
//
//   example: { start: { x: 0, y: 5 }, gains: [0, 0.3] }
//
// A setting is a literal, read as a port literal is: a map or a nested list too. The Io that
// takes it holds it to a type, as a port does.
using IoSettings = std::map<std::string, Settings, std::less<>>;
std::expected<IoSettings, std::vector<std::string>> io_settings_from_yaml(std::string_view text);

}  // namespace poseidon
