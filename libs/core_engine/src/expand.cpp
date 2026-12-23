#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

constexpr std::size_t kEntry = 16;  // bytes, about, of a value that is empty

std::size_t size_of(const Value& value);
std::size_t size_of(const Type& type) {
  std::size_t size = kEntry + type.name.size();
  for (const Type& item : type.item) {
    size += size_of(item);
  }
  for (const FieldSpec& field : type.fields) {
    size += field.name.size() + size_of(field.type) + size_of(field.fallback);
  }
  for (const std::string& symbol : type.symbols) {
    size += kEntry + symbol.size();
  }
  return size;
}

std::size_t size_of(const Value& value) {
  std::size_t size = kEntry;
  if (const auto* text = std::get_if<std::string>(&value)) {
    size += text->size();
  } else if (const auto* list = std::get_if<List>(&value)) {
    for (const Value& item : *list) {
      size += size_of(item);
    }
  } else if (const auto* record = std::get_if<Record>(&value)) {
    for (const Field& field : *record) {
      size += field.name.size() + size_of(field.value);
    }
  }
  return size;
}

class Expander {
 public:
  Expander(const Library& library, const Registry& registry)
      : library_{&library}, registry_{&registry}, world_{world_keys(registry)} {}

  // Without arguments the mission's own ports stay as they are written.
  std::expected<TreeDef, std::vector<std::string>> run(const TreeDef& mission,
                                                       const Arguments* arguments) {
    made_.name = mission.name;
    made_.keys = mission.keys;
    if (mission.refused) {
      return std::unexpected{std::vector{mission.refused->why}};
    }
    try {
      Scope scope;
      if (arguments != nullptr) {
        scope = open(mission.interface, {arguments->begin(), arguments->end()}, "");
      } else {
        for (const Port& port : mission.interface) {
          scope.emplace(port.name, Ref{port.name});
          kept_.insert(port.name);
        }
      }
      for (const auto& [key, type] : mission.keys) {
        if (key.contains('#')) {  // the mark of a subtree's own key, once expanded
          errors_.push_back("key '" + key + "' has a '#', which a mission's key cannot");
        }
        if (scope.contains(key)) {
          errors_.push_back("key '" + key + "' is also a port");
        }
      }
      made_.root = node(mission.root, scope, 1);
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
  // port, or that use's copy of a private key. Nothing is an input that the use left out.
  using Scope = std::map<std::string, std::optional<Binding>, std::less<>>;
  using Ports = std::map<std::string, Binding, std::less<>>;

  // Room for one more key, port or path. Every use of a subtree copies all of its, so a few lines
  // can ask for more than there is memory.
  void spend(const std::string& name, std::size_t size) {
    size_ += name.size() + size;
    if (size_ > kMaxSize) {
      throw std::length_error(
          "the keys, ports and paths take more than 4 MiB with subtrees written out");
    }
  }

  // Whether the type or subtree that the node names has an input of this name.
  [[nodiscard]] bool has_input(const NodeDef& node, const std::string& name) const {
    const auto among = [&name](const std::vector<Port>& ports) {
      const auto port = std::ranges::find(ports, name, &Port::name);
      return port != ports.end() && port->direction == Port::Direction::In;
    };
    if (const NodeManifest* manifest = registry_->find_node(node.type); manifest != nullptr) {
      return among(manifest->ports);
    }
    const auto saved = library_->find(node.type);
    return saved != library_->end() && among(saved->second.interface);
  }

  // How an error begins.
  static std::string named(const std::string& path, const std::string& type) {
    return std::format("node {} ({}): ", path, type);
  }

  // The node as the mission sees it, with the nodes of the subtree it names below it.
  NodeDef node(const NodeDef& def, const Scope& scope, std::size_t depth) {
    if (++visits_ > kMaxNodes || depth > kMaxDepth) {  // a refused use is a visit too
      throw std::length_error(std::format(
          "the mission has more than {} nodes, or is more than {} deep", kMaxNodes, kMaxDepth));
    }
    const std::string path = inside_ + std::to_string(def.id);
    const std::string where = named(path, def.type);
    spend(path, 0);  // it goes into every event of the node, and grows with each use around it
    NodeDef made{.type = def.type, .ports = {}, .children = {}, .id = def.id};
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
      const bool left_out = outer != scope.end() && !outer->second;
      if (left_out && has_input(def, port)) {
        continue;  // left out here too, so this port's own default counts
      }
      // An output is discarded instead: its default can be a key, which nobody asked to write.
      Binding bound = outer == scope.end() ? binding : outer->second.value_or(Unbound{});
      spend(port, size_of(bound));
      made.ports.emplace(port, std::move(bound));
    }
    if (const auto saved = library_->find(def.type); saved != library_->end()) {
      if (saved->second.refused) {
        errors_.push_back(where + "its file is no tree: " + saved->second.refused->why);
        return made;
      }
      made.children = def.children;
      use(saved->second, made, path, depth);
      return made;
    }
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

  // What a use or a start binds to one interface port: what it gives, or else the port's default.
  Binding bind(const Port& port, const Ports& given, const std::string& where) {
    const auto bound = given.find(port.name);
    const Binding& binding = bound == given.end() ? port.fallback : bound->second;
    spend(port.name, size_of(binding));
    const Type* type = nullptr;
    if (const auto* ref = std::get_if<Ref>(&binding)) {
      const auto& keys = world_.contains(ref->key) ? world_ : made_.keys;
      const auto key = keys.find(ref->key);
      if (key == keys.end() || kept_.contains(ref->key)) {
        return binding;  // the compiler's to report, at the node that needs the key
      }
      type = &key->second;
    }
    auto fitted = fit_binding(port, binding, type);
    if (!fitted) {
      errors_.push_back(std::format("{}port '{}' {}", where, port.name, fitted.error()));
    }
    return fitted.value_or(binding);
  }

  // The ports of an interface, with what a use or a start gives them.
  Scope open(const std::vector<Port>& interface, const Ports& given, const std::string& where) {
    Scope scope;
    for (const auto& [name, binding] : given) {
      if (!std::ranges::contains(interface, name, &Port::name)) {
        errors_.push_back(std::format("{}no port '{}'", where, name));
      }
    }
    for (const Port& port : interface) {
      Binding bound = bind(port, given, where);
      const bool left_out = port.direction == Port::Direction::In && !given.contains(port.name) &&
                            std::holds_alternative<Unbound>(port.fallback);
      scope.emplace(port.name, left_out ? std::nullopt : std::optional{std::move(bound)});
    }
    return scope;
  }

  // Puts the subtree's root below the node that names it, with that node's bindings in the place of
  // the subtree's interface ports.
  void use(const TreeDef& subtree, NodeDef& call, const std::string& path, std::size_t depth) {
    const std::string where = named(path, call.type);
    if (const std::string_view refused = refusal(call); !refused.empty()) {
      errors_.push_back(where + std::string{refused});
      return;
    }
    Scope scope = open(subtree.interface, call.ports, where);
    const std::string prefix = std::format("{}#{}.", tree_name(call.type), path);
    for (const auto& [key, type] : subtree.keys) {
      spend(prefix + key, size_of(type));
      if (!scope.emplace(key, Ref{prefix + key}).second ||
          !made_.keys.emplace(prefix + key, type).second) {
        errors_.push_back(
            std::format("{}key '{}' is also a port, or a key of the mission", where, key));
      }
    }
    uses_.push_back(call.type);
    const std::string outside = std::exchange(inside_, path + "/");
    call.children.push_back(node(subtree.root, scope, depth + 1));
    call.subtree = true;
    inside_ = outside;
    uses_.pop_back();
  }

  const Library* library_;
  const Registry* registry_;
  std::map<std::string, Type, std::less<>> world_;
  TreeDef made_;
  std::vector<std::string> errors_;
  std::set<std::string> kept_;     // the mission's own ports, if they stay as they are written
  std::vector<std::string> uses_;  // the subtrees being expanded, outermost first
  std::string inside_;             // the path of the innermost of them, and a `/`
  std::size_t size_ = 0;           // of the keys and ports made
  std::size_t visits_ = 0;         // nodes looked at
};

std::uint32_t largest_id(const NodeDef& node) {
  std::uint32_t largest = node.id;
  for (const NodeDef& child : node.children) {
    largest = node.subtree ? largest : std::max(largest, largest_id(child));
  }
  return largest;
}
void number(NodeDef& node, std::uint32_t& last) {
  node.id = node.id != 0 ? node.id : ++last;
  if (!node.subtree) {  // what is below has the ids of another file
    for (NodeDef& child : node.children) {
      number(child, last);
    }
  }
}

}  // namespace

std::uint32_t number(NodeDef& root) {
  std::uint32_t last = largest_id(root);
  number(root, last);
  return last;
}

std::size_t size_of(const Binding& binding) {
  if (const auto* ref = std::get_if<Ref>(&binding)) {
    return kEntry + ref->key.size();
  }
  const auto* literal = std::get_if<Value>(&binding);
  return literal == nullptr ? kEntry : size_of(*literal);
}

std::size_t size_of(const std::map<std::string, Binding, std::less<>>& ports) {
  std::size_t size = 0;
  for (const auto& [port, binding] : ports) {
    size += port.size() + size_of(binding);
  }
  return size;
}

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
                                                        const Registry& registry,
                                                        const Arguments& arguments) {
  return Expander{library, registry}.run(mission, &arguments);
}

std::expected<TreeDef, std::vector<std::string>> outline(const TreeDef& mission,
                                                         const Library& library,
                                                         const Registry& registry) {
  return Expander{library, registry}.run(mission, nullptr);
}

}  // namespace poseidon
