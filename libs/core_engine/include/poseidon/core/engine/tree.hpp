#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

// A tree as a client writes it. A port the tree does not bind takes its manifest default.
struct NodeDef {
  std::string type;
  std::map<std::string, Binding, std::less<>> ports;
  std::vector<NodeDef> children;
  // Who the node is in its file, also across edits. 0: not given yet, see number.
  std::uint32_t id = 0;
  // Set by expand on a node that uses a subtree. Its one child is then the subtree's root, and the
  // ids below it are of the subtree's file.
  bool subtree = false;
  bool operator==(const NodeDef&) const = default;
};
// A file that is no tree: why, and the text it has, so that a change to it can be seen.
struct Refused {
  std::string why;
  std::string text;
  bool operator==(const Refused&) const = default;
};
struct TreeDef {
  std::string name;
  std::map<std::string, Type, std::less<>> keys;  // the tree's private blackboard keys
  NodeDef root;
  // What a robot that flies it is to its team, such as "scout". Empty: nothing. A tree used as a
  // node adds none.
  // NOLINTNEXTLINE(readability-redundant-member-init): lets `{.name = ...}` leave it out
  std::string role = {};
  bool wants_fallback = true;
  // The ports it shows whoever runs it: a tree that uses it as a node binds them, and a start gives
  // its inputs their values. With any it is called a subtree.
  // NOLINTNEXTLINE(readability-redundant-member-init): lets `{.name = ...}` leave it out
  std::vector<Port> interface = {};
  // Set when its file is no tree. The name is taken all the same, and expand refuses it.
  std::optional<Refused> refused = std::nullopt;
  bool operator==(const TreeDef&) const = default;
};

// Whether this can be the name of a tree or a role: 1 to 64 letters, digits, '_' and '-'.
bool is_name(const std::string& text);

// The largest id a file may give a node. What is above it is left for the nodes that edits add.
inline constexpr std::uint32_t kMaxId = 1'000'000'000;
// Gives an id to every node of a file that has none: the next above the largest there is, depth
// first, so 1, 2, 3 in a file that has no ids. Returns the largest there is then.
std::uint32_t number(NodeDef& root);

// The most nodes one tree may hold and the most levels it may have, as text and once its
// subtrees are expanded.
inline constexpr std::size_t kMaxNodes = 10'000;
inline constexpr std::size_t kMaxDepth = 100;
// The most bytes of a node's type as a client or a file writes it: every error at a node repeats
// it.
inline constexpr std::size_t kMaxType = 200;
// The most bytes, as size_of counts them, of a mission's keys, bindings and paths, once its
// subtrees are expanded.
inline constexpr std::size_t kMaxSize = 4U << 20U;

// One saved content of a tree. It never changes, so two Cores that hold the same hash hold the same
// tree, down to every subtree in it.
struct Revision {
  std::string name;
  std::string hash;  // 32 bytes. Empty: not saved, as it or a subtree it uses does not compile
  // What a node names it by: `LoiterFor@` and the 64 hex digits, or the name alone if it is not
  // saved.
  [[nodiscard]] std::string key() const;
  bool operator==(const Revision&) const = default;
};
// Bytes as text, two lowercase hex digits each.
std::string hex(std::string_view bytes);
std::string from_hex(const std::string& digits);
// The name in a revision's key: `LoiterFor`. Of any other text, the text.
std::string_view tree_name(std::string_view key);
std::optional<Revision> revision_of(const std::string& key);

// Saved trees by what a node names them by, a name or a revision's key. Where they are kept (files,
// a database) is the caller's business.
using Library = std::map<std::string, TreeDef, std::less<>>;

// What a port takes, for a node's port and a subtree's interface port alike. The binding, with a
// literal in the port's type, or why the port refuses it, in words that follow the port's name.
// `key` is the type of the key a Ref names, null when nothing declares that key.
std::expected<Binding, std::string> fit_binding(const Port& port, const Binding& binding,
                                                const Type* key);

std::string unknown_ports(std::string_view kind,
                          const std::map<std::string, Binding, std::less<>>& given,
                          const std::vector<Port>& ports);

// About what a binding takes in memory: 16 bytes for each value in it, and its text
// or its key's name.
std::size_t size_of(const Binding& binding);
// Of a node's ports, with their names.
std::size_t size_of(const std::map<std::string, Binding, std::less<>>& ports);

// What a start gives the inputs of the mission's interface, by port: values, never keys.
using Arguments = std::map<std::string, Value, std::less<>>;

// The mission with that tree's nodes below every node whose type names a saved tree, or every
// reason it cannot be. The result is for compile. A start is held to the mission's interface as a
// use is to a subtree's, and its arguments are in the place of the ports, as literals: a value that
// a port refuses is refused here or by compile, before flight. An output that the mission shows is
// a key of its own, `#found`. Inside a subtree a `$name` is one of its interface ports, one of its
// own keys or a world key. When a use leaves out an input that has no default, the input it is
// passed to is left out too. Each use gets its own copy of the subtree's keys, named
// `<subtree>#<path of the use>.<key>`, without the hash.
std::expected<TreeDef, std::vector<std::string>> expand(const TreeDef& mission,
                                                        const Library& library,
                                                        const Registry& registry,
                                                        const Arguments& arguments = {});
// The same for a reader, before there is a start: a `$name` that is a port of the mission's own
// interface stays as it is written. Not for compile.
std::expected<TreeDef, std::vector<std::string>> outline(const TreeDef& mission,
                                                         const Library& library,
                                                         const Registry& registry);

// The world: every key the registered Ios declare, telemetry and commands, with its type.
std::map<std::string, Type, std::less<>> world_keys(const Registry& registry);

// What the registered nodes need of the world and no Io provides: one line per missing key, with
// the node ports that default to it: `no Io declares 'example.level': Fill.level, Hold.level`.
// It is what expand and compile will refuse, known before there is a mission: a mission that
// leaves such a port unbound does not compile, and one that binds it to something else flies.
std::vector<std::string> unprovided(const Registry& registry);

struct PeerKey {
  std::string role;
  std::string key;
  [[nodiscard]] std::string name() const { return std::string{kPeer} + role + "." + key; }
  auto operator<=>(const PeerKey&) const = default;
};
std::optional<PeerKey> peer_key(std::string_view name);

// A validated tree, flat and immutable. A node is named by its index, in depth-first order from
// the root at 0. Its `path` is what people, clients and a live edit know it by: its id, after
// the ids of the nodes that use the subtrees it is in, outermost first: `8/3` is node 3 of the
// subtree that node 8 of the mission uses. Manifests point into the registry, which must outlive
// the tree.
struct Tree {
  // What a port resolved to: nothing, a literal, a blackboard slot index, or another robot's key.
  using Bound = std::variant<Unbound, Stored, std::size_t, PeerKey>;
  struct Node {
    const NodeManifest* manifest = nullptr;
    std::vector<Bound> ports;  // parallel to manifest->ports
    std::vector<std::size_t> children;
    std::string path;
    std::string type;  // the manifest's name, or the subtree that the node uses
  };
  std::string name;  // its definition's, and so are the next two
  std::string role;
  bool wants_fallback = true;
  using Keys = std::map<std::string, Type, std::less<>>;
  std::shared_ptr<const Keys> keys = std::make_shared<const Keys>();
  std::vector<Node> nodes;
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string hash = {};
  // NOLINTNEXTLINE(readability-redundant-member-init)
  Arguments arguments = {};
};

// The tree, or every reason it cannot run: an unknown node type or port, a wrong child count, a
// type mismatch, a literal its port's check refuses, a required input left unbound, a key nobody
// declares, provides or writes, an id used twice, more than kMaxNodes or kMaxDepth. An error names
// a node by its path. Nodes without an id are numbered first. `given` names the private keys that
// are written from outside the tree.
std::expected<Tree, std::vector<std::string>> compile(
    TreeDef def, const Registry& registry, const std::set<std::string, std::less<>>& given = {});

// Registers Sequence, Fallback and Parallel.
void add_composites(Registry& registry);

}  // namespace poseidon
