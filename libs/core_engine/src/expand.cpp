#include <algorithm>
#include <format>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

class Expander {
 public:
  Expander(const Library& library, const Registry& registry)
      : library_{&library}, registry_{&registry}, world_{world_keys(registry)} {}

  std::expected<TreeDef, std::vector<std::string>> run(const TreeDef& mission) {
    made_.name = mission.name;
    made_.keys = mission.keys;
    if (mission.interface) {
      errors_.push_back("tree '" + mission.name + "' is a subtree, and only a mission can start");
    }
    for (const auto& [key, type] : mission.keys) {
      if (key.contains('#')) {  // the mark of a subtree's own key, once expanded
        errors_.push_back("key '" + key + "' has a '#', which a mission's key cannot");
      }
    }
    try {
      made_.root = node(mission.root, {}, 1);
    } catch (const std::length_error& error) {
      errors_.emplace_back(error.what());
    }
    if (errors_.empty()) {
      return std::move(made_);
    }
    return std::unexpected{std::move(errors_)};
  }

 private:
  // What a `$name` written inside one use of a subtree is outside it: the binding of an interface
  // port, or that use's copy of a private key.
  using Scope = std::map<std::string, Binding, std::less<>>;

  // The node as the mission sees it. `where` names it by the id the compiler will give it.
  NodeDef node(const NodeDef& def, const Scope& scope, std::size_t depth) {
    if (++visits_ > kMaxNodes || depth > kMaxDepth) {  // a refused use is a visit too
      throw std::length_error(std::format(
          "the mission has more than {} nodes, or is more than {} deep", kMaxNodes, kMaxDepth));
    }
    const std::string where = std::format("node {} ({}): ", count_, def.type);
    NodeDef made{.type = def.type, .ports = {}, .children = {}};
    for (const auto& [port, binding] : def.ports) {
      const auto* ref = std::get_if<Ref>(&binding);
      const auto outer = ref == nullptr ? scope.end() : scope.find(ref->key);
      // A mission cannot name a subtree's own key, and a subtree cannot name a mission's.
      if (ref != nullptr && outer == scope.end() &&
          (uses_.empty() ? ref->key.contains('#') : !world_.contains(ref->key))) {
        errors_.push_back(std::format("{}port '{}' needs key '{}', which {} does not have", where,
                                      port, ref->key,
                                      uses_.empty() ? "the mission" : "subtree " + uses_.back()));
      }
      made.ports.emplace(port, outer == scope.end() ? binding : outer->second);
    }
    if (const auto saved = library_->find(def.type); saved != library_->end()) {
      made.children = def.children;
      return use(saved->second, made, where, depth);
    }
    ++count_;
    for (const NodeDef& child : def.children) {
      made.children.push_back(node(child, scope, depth + 1));
    }
    return made;
  }

  // Why this node cannot be a use of a subtree, or nothing.
  [[nodiscard]] std::string_view refusal(const NodeDef& call) const {
    if (registry_->find_node(call.type) != nullptr) {
      return "is both a node type and a saved tree";
    }
    if (!call.children.empty()) {
      return "is a subtree and takes no children";
    }
    const bool endless = std::ranges::contains(uses_, call.type) || uses_.size() == kMaxDepth;
    return endless ? "uses itself, or is too many subtrees down" : "";
  }

  // What a use binds to one interface port: what its node says, or else the port's default.
  Binding bind(const Port& port, const NodeDef& call, const std::string& where) {
    const bool input = port.direction == Port::Direction::In;
    const auto bound = call.ports.find(port.name);
    Binding binding = bound == call.ports.end() ? port.fallback : bound->second;
    if (const auto* literal = std::get_if<Value>(&binding)) {
      auto typed = coerce(*literal, port.type);
      if (typed && input) {
        return *std::move(typed);
      }
      errors_.push_back(
          std::format("{}port '{}' {}", where, port.name,
                      input ? typed.error_or("") : "is an output and cannot take a literal"));
    } else if (const auto* ref = std::get_if<Ref>(&binding)) {
      // A key nothing declares is the compiler's to report, at the node that needs it.
      const auto& keys = world_.contains(ref->key) ? world_ : made_.keys;
      if (const auto key = keys.find(ref->key); key != keys.end() && !binds(port, key->second)) {
        errors_.push_back(std::format("{}port '{}' is a {} but key '{}' is a {}", where, port.name,
                                      type_name(port.type), ref->key, type_name(key->second)));
      }
    } else if (!may_be_unbound(port)) {
      errors_.push_back(std::format("{}port '{}' is required", where, port.name));
    }
    return binding;
  }

  // The subtree's root in place of the node that names it, with that node's bindings in the
  // place of the subtree's interface ports.
  NodeDef use(const TreeDef& subtree, const NodeDef& call, const std::string& where,
              std::size_t depth) {
    const std::string_view refused = refusal(call);
    if (!subtree.interface || !refused.empty()) {
      errors_.push_back(
          where + (refused.empty() ? "is a saved mission, not a subtree" : std::string{refused}));
      return call;
    }
    const std::vector<Port>& interface = *subtree.interface;
    Scope scope;
    for (const auto& [name, binding] : call.ports) {
      if (!std::ranges::contains(interface, name, &Port::name)) {
        errors_.push_back(std::format("{}no port '{}'", where, name));
      }
    }
    for (const Port& port : interface) {
      scope.emplace(port.name, bind(port, call, where));
    }
    const std::string prefix = std::format("{}#{}.", tree_name(call.type), ++used_);
    for (const auto& [key, type] : subtree.keys) {
      if (!scope.emplace(key, Ref{prefix + key}).second ||
          !made_.keys.emplace(prefix + key, type).second) {
        errors_.push_back(
            std::format("{}key '{}' is also a port, or a key of the mission", where, key));
      }
    }
    uses_.push_back(call.type);
    NodeDef root = node(subtree.root, scope, depth);
    uses_.pop_back();
    return root;
  }

  const Library* library_;
  const Registry* registry_;
  std::map<std::string, Type, std::less<>> world_;
  TreeDef made_;
  std::vector<std::string> errors_;
  std::vector<std::string> uses_;  // the subtrees being expanded, outermost first
  std::size_t visits_ = 0;         // nodes and uses looked at
  std::size_t count_ = 0;          // nodes made
  std::size_t used_ = 0;           // subtrees used
};

}  // namespace

std::string Revision::key() const { return hash.empty() ? name : name + "@" + hex(hash); }
std::string hex(std::string_view bytes) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string text;
  for (const char byte : bytes) {
    const auto value = static_cast<unsigned char>(byte);
    text += {kDigits.at(value / 16U), kDigits.at(value % 16U)};
  }
  return text;
}
std::string_view tree_name(std::string_view key) { return key.substr(0, key.find('@')); }

std::map<std::string, Type, std::less<>> world_keys(const Registry& registry) {
  std::map<std::string, Type, std::less<>> world;
  for (const IoManifest& manifest : registry.ios()) {
    for (const auto* keys : {&manifest.telemetry, &manifest.commands}) {
      for (const Key& key : *keys) {
        world.emplace(key.name, key.type);
      }
    }
  }
  return world;
}

std::vector<std::string> unprovided(const Registry& registry) {
  const auto world = world_keys(registry);
  std::map<std::string, std::string, std::less<>> wanted;  // by key: the ports that default to it
  for (const NodeManifest& node : registry.nodes()) {
    for (const Port& port : node.ports) {
      const auto* needed = std::get_if<Ref>(&port.fallback);
      if (needed != nullptr && !world.contains(needed->key)) {
        std::string& ports = wanted[needed->key];
        ports += std::format("{}{}.{}", ports.empty() ? "" : ", ", node.name, port.name);
      }
    }
  }
  std::vector<std::string> lines;
  lines.reserve(wanted.size());
  for (const auto& [key, ports] : wanted) {
    lines.push_back(std::format("no Io declares '{}': {}", key, ports));
  }
  return lines;
}

std::expected<TreeDef, std::vector<std::string>> expand(const TreeDef& mission,
                                                        const Library& library,
                                                        const Registry& registry) {
  return Expander{library, registry}.run(mission);
}

}  // namespace poseidon
