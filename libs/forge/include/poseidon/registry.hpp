#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/export.hpp"
#include "poseidon/io.hpp"
#include "poseidon/node.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

// Bumped on any change that breaks a built plugin. The Core refuses a plugin built for another.
inline constexpr int kForgeAbi = 3;  // 3: the type system of ADR 0004

// A reference to a blackboard key, written `$name` in YAML.
struct Ref {
  std::string key;
  bool operator==(const Ref&) const = default;
};
// What a port is bound to. Unbound is only legal as a default: it makes an input port required
// and an output port discarded.
struct Unbound {
  bool operator==(const Unbound&) const = default;
};
using Binding = std::variant<Unbound, Value, Ref>;

// What a port's value must be, in words that follow "must be", or nothing when the value is
// that. The value is of the port's type.
using Check = std::string_view (*)(const Value&);

struct Port {
  enum class Direction : std::uint8_t { In, Out };
  std::string name;
  Direction direction;
  Type type;
  std::string description;  // meaning and units
  // Used when the tree does not bind the port. A Ref to a world-scope key is how a node
  // declares the telemetry and commands it requires.
  Binding fallback;
  // Asked by the Core of a literal when a tree is compiled or edited, and of a key's value when
  // the node reads it. So a tree with a bad literal never runs, and a node never sees a bad value.
  Check check = nullptr;
  bool operator==(const Port&) const = default;
};

inline Port in(std::string name, Type type, std::string description, Binding fallback = {},
               Check check = nullptr) {
  return {.name = std::move(name),
          .direction = Port::Direction::In,
          .type = std::move(type),
          .description = std::move(description),
          .fallback = std::move(fallback),
          .check = check};
}
inline Port out(std::string name, Type type, std::string description, Binding fallback = {}) {
  return {.name = std::move(name),
          .direction = Port::Direction::Out,
          .type = std::move(type),
          .description = std::move(description),
          .fallback = std::move(fallback),
          .check = nullptr};
}

// Kind fixes the number of children: none, none, exactly one, any.
enum class Kind : std::uint8_t { Action, Condition, Decorator, Composite };

struct NodeManifest {
  std::string name;  // the `type:` in a tree
  Kind kind;
  std::string description;
  std::vector<Port> ports;
  std::function<std::unique_ptr<Node>()> make;
};

struct IoManifest {
  std::string name;
  std::string description;
  std::vector<Key> telemetry;
  std::vector<Key> commands;
  std::function<std::unique_ptr<Io>(Ingest&, const Settings&)> make;
};

// The factory for node class T, for NodeManifest::make.
template <class T>
std::unique_ptr<Node> make() {
  return std::make_unique<T>();
}

// Everything the Core can do, and the source of the catalog. Filled once at startup.
class POSEIDON_FORGE_EXPORT Registry {
 public:
  // Both throw std::invalid_argument on a duplicate name, a manifest that is not usable, or a
  // struct or enum that another manifest described differently under the same name.
  void add(NodeManifest manifest);
  void add(IoManifest manifest);

  [[nodiscard]] const NodeManifest* find_node(std::string_view name) const;
  [[nodiscard]] const std::vector<NodeManifest>& nodes() const { return nodes_; }
  [[nodiscard]] const std::vector<IoManifest>& ios() const { return ios_; }
  // Every struct and enum a port or key uses, by name.
  [[nodiscard]] const std::map<std::string, Type, std::less<>>& types() const { return types_; }

 private:
  std::map<std::string, Type, std::less<>> types_;
  std::vector<NodeManifest> nodes_;
  std::vector<IoManifest> ios_;
};

}  // namespace poseidon

// A plugin's one entry point. Usage: POSEIDON_PLUGIN(registry) { registry.add(...); }
// It defines the only two symbols a plugin exports, so a plugin needs no export header.
// NOLINTBEGIN(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
#define POSEIDON_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#define POSEIDON_PLUGIN(registry)                                                 \
  POSEIDON_PLUGIN_EXPORT int poseidon_forge_abi() { return poseidon::kForgeAbi; } \
  POSEIDON_PLUGIN_EXPORT void poseidon_register(poseidon::Registry& registry)
// NOLINTEND(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
