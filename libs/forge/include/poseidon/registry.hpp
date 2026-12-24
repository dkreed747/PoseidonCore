#pragma once

#include <concepts>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/export.hpp"
#include "poseidon/io.hpp"
#include "poseidon/link.hpp"
#include "poseidon/node.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

// Bumped on any change that breaks a built plugin. The Core refuses a plugin built for another.
inline constexpr int kForgeAbi = 20;  // 20: `shared` takes a max age for the other robots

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

// A kind of link. The platform file makes any number of it, each an entry with a name of its own:
//   links: { rf: { type: <name>, <setting>: <value> } }
struct LinkManifest {
  std::string name;  // the `type:` of an entry
  std::string description;
  // Throws for a setting it cannot use, which stops the Core. `type` is not among the settings.
  std::function<std::unique_ptr<Link>(Mesh&, const Settings&)> make;
};

// The factory for node class T, for NodeManifest::make.
template <class T>
std::unique_ptr<Node> make() {
  return std::make_unique<T>();
}

// What node class T is: its kind from its base class, its ports from its In and Out members.
template <std::derived_from<Node> T>
NodeManifest manifest(const std::string& name, const std::string& description) {
  static_assert(
      requires { requires std::same_as<decltype(T::kKind), const Kind>; },
      "A node class derives from poseidon::Action, Condition or Decorator.");
  static_assert(!std::is_abstract_v<T>,
                "This node class leaves a function of its base class without an override: "
                "on_tick, evaluate, or tick.");
  static_assert(std::is_abstract_v<T> || std::default_initializable<T>,
                "registry.add<T> makes a T from nothing to read its ports. Give the node class a "
                "public constructor that takes no arguments, or register a NodeManifest by hand.");
  try {
    return {.name = name,
            .kind = T::kKind,
            .description = description,
            .ports = T{}.ports(),
            .make = make<T>};
  } catch (const std::exception& error) {
    throw std::invalid_argument("node '" + name + "' could not be made: " + error.what());
  }
}

// Everything the Core can do, and the source of the catalog. Filled once at startup.
class POSEIDON_FORGE_EXPORT Registry {
 public:
  // Each throws std::invalid_argument on a duplicate name, a manifest that is not usable, or a
  // struct or enum that another manifest described differently under the same name.
  void add(NodeManifest manifest);
  // Node class T under the `type:` a tree names it by: registry.add<Within>("Within", "Checks").
  template <std::derived_from<Node> T>
  void add(const std::string& name, const std::string& description) {
    add(manifest<T>(name, description));
  }
  void add(IoManifest manifest);
  void add(LinkManifest manifest);

  [[nodiscard]] const NodeManifest* find_node(std::string_view name) const;
  [[nodiscard]] const std::vector<NodeManifest>& nodes() const { return nodes_; }
  [[nodiscard]] const std::vector<IoManifest>& ios() const { return ios_; }
  [[nodiscard]] const std::vector<LinkManifest>& links() const { return links_; }
  // Every struct and enum a port or key uses, by name.
  [[nodiscard]] const TypeTable& types() const { return types_; }

 private:
  TypeTable types_;
  std::vector<NodeManifest> nodes_;
  std::vector<IoManifest> ios_;
  std::vector<LinkManifest> links_;
};

}  // namespace poseidon

// NOLINTBEGIN(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
#define POSEIDON_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
// A plugin's one entry point. Usage: POSEIDON_PLUGIN(registry) { registry.add(...); }
// It defines the only two symbols a plugin exports, so a plugin needs no export header.
#define POSEIDON_PLUGIN(registry)                                                 \
  POSEIDON_PLUGIN_EXPORT int poseidon_forge_abi() { return poseidon::kForgeAbi; } \
  POSEIDON_PLUGIN_EXPORT void poseidon_register(poseidon::Registry& registry)
// NOLINTEND(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
