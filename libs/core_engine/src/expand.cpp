#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <regex>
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
    made_.role = mission.role;
    made_.keys = mission.keys;
    if (mission.refused) {
      return std::unexpected{std::vector{mission.refused->why}};
    }
    refuse_peer_names(mission, "");
    try {
      Scope scope;
      if (arguments != nullptr) {
        scope = begin(mission.interface, {arguments->begin(), arguments->end()});
        if (!errors_.empty()) {  // each would come again at every node the input is passed to
          return std::unexpected{std::move(errors_)};
        }
        for (const Port& port : mission.interface) {
          if (port.direction == Port::Direction::Out) {  // a node of the mission may read it too
            const Ref key{"#" + port.name};              // no key in a file has a '#'
            made_.keys.emplace(key.key, port.type);
            scope.at(port.name).binding = key;
          }
        }
      } else {
        for (const Port& port : mission.interface) {
          scope.emplace(port.name, Given{.binding = Ref{port.name}, .input = {}});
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
  // port, or that use's copy of a private key. Nothing is an input that the use left out. `input`
  // is the one of the mission that it comes from, once there is a start.
  struct Given {
    std::optional<Binding> binding;
    std::string input;
  };
  using Scope = std::map<std::string, Given, std::less<>>;
  using Ports = std::map<std::string, Binding, std::less<>>;
  using Inputs = std::map<std::string, std::string, std::less<>>;  // of the mission, by port

  // Room for one more key, port or path. Every use of a subtree copies all of its, so a few lines
  // can ask for more than there is memory.
  void spend(const std::string& name, std::size_t size) {
    size_ += name.size() + size;
    if (size_ > kMaxSize) {
      throw std::length_error(
          "the keys, ports and paths take more than 4 MiB with subtrees written out");
    }
  }

  // The input of this name that the type or subtree has which the node names, or null.
  [[nodiscard]] const Port* input(const NodeDef& node, const std::string& name) const {
    const NodeManifest* manifest = registry_->find_node(node.type);
    const auto saved = library_->find(node.type);
    if (manifest == nullptr && saved == library_->end()) {
      return nullptr;
    }
    const auto& ports = manifest != nullptr ? manifest->ports : saved->second.interface;
    const auto port = std::ranges::find(ports, name, &Port::name);
    return port != ports.end() && port->direction == Port::Direction::In ? &*port : nullptr;
  }

  // How an error begins.
  static std::string named(const std::string& path, const std::string& type) {
    return std::format("node {} ({}): ", path, type);
  }

  // What the binding of that port is outside: what its name stands for, or else itself.
  Given look_up(const Binding& binding, const Scope& scope, const std::string& where,
                const std::string& port) {
    const auto* ref = std::get_if<Ref>(&binding);
    const auto outer = ref == nullptr ? scope.end() : scope.find(ref->key);
    if (outer != scope.end()) {
      return outer->second;
    }
    // A mission cannot name a subtree's own key, and a subtree cannot name a mission's.
    if (ref != nullptr && (uses_.empty() ? ref->key.contains('#')
                                         : !world_.contains(ref->key) && !peer_key(ref->key))) {
      errors_.push_back(std::format("{}port '{}' needs key '{}', which {} does not have", where,
                                    port, ref->key,
                                    uses_.empty() ? "the mission" : "subtree " + uses_.back()));
    }
    return {.binding = binding, .input = {}};
  }

  // Reports a value that the port refuses. The compiler would, but only here is it known which
  // input of the mission it came from.
  void trace(const Port& port, const Binding& value, const std::string& where,
             const std::string& input) {
    if (std::holds_alternative<Ref>(value)) {
      return;
    }
    if (const auto fits = fit_binding(port, value, nullptr); !fits) {
      errors_.push_back(
          std::format("{}port '{}' {} (input '{}')", where, port.name, fits.error(), input));
      spend(errors_.back(), 0);  // the name of one input can come again at every node
    }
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
    Inputs inputs;
    for (const auto& [port, binding] : def.ports) {
      const Given given = look_up(binding, scope, where, port);
      const Port* wanted = input(def, port);
      const bool left_out = !given.binding && wanted != nullptr;
      // An output is discarded instead: its default can be a key, which nobody asked to write.
      Binding bound = given.binding.value_or(Unbound{});
      spend(port, size_of(bound));
      if (wanted != nullptr && !given.input.empty()) {
        inputs.emplace(port, given.input);
        trace(*wanted, left_out ? wanted->fallback : bound, where, given.input);
      }
      if (left_out) {
        continue;  // left out here too, so this port's own default counts
      }
      made.ports.emplace(port, std::move(bound));
    }
    if (const auto saved = library_->find(def.type); saved != library_->end()) {
      if (saved->second.refused) {
        errors_.push_back(where + "its file is no tree: " + saved->second.refused->why);
        return made;
      }
      made.children = def.children;
      use(saved->second, made, inputs, depth);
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

  // What a use or a start binds to one interface port, in the port's type, and why the port does
  // not take it, if so. Nothing is an input that is left out and has no default.
  std::pair<std::optional<Binding>, std::string> bind(const Port& port, const Ports& given) {
    const auto found = given.find(port.name);
    const Binding& binding = found == given.end() ? port.fallback : found->second;
    spend(port.name, size_of(binding));
    const Type* type = nullptr;
    if (const auto* ref = std::get_if<Ref>(&binding)) {
      const auto& keys = world_.contains(ref->key) ? world_ : made_.keys;
      const auto key = keys.find(ref->key);
      if (key == keys.end() || kept_.contains(ref->key)) {
        return {binding, ""};  // the compiler's to report, at the node that needs the key
      }
      type = &key->second;
    }
    const auto fitted = fit_binding(port, binding, type);
    const bool left_out = port.direction == Port::Direction::In && found == given.end() &&
                          std::holds_alternative<Unbound>(port.fallback);
    return {left_out ? std::nullopt : std::optional{fitted.value_or(binding)},
            fitted ? "" : fitted.error()};
  }

  // Reports what a use or a start gives that the interface does not take. A start is nowhere, and
  // takes no output.
  void strays(const std::vector<Port>& interface, const Ports& given, const std::string& where) {
    const bool start = where.empty();
    const auto before = errors_.size();
    for (const auto& [name, binding] : given) {
      const auto port = std::ranges::find(interface, name, &Port::name);
      const bool taken =
          port != interface.end() && (!start || port->direction == Port::Direction::In);
      if (!taken) {
        errors_.push_back(std::format("{}no {} '{}'", where, start ? "input" : "port", name));
      }
    }
    if (start && errors_.size() > before) {  // once, however many there are
      errors_.push_back("the mission's inputs: " + inputs_of(interface));
    }
  }
  static std::string inputs_of(const std::vector<Port>& interface) {
    std::string names;
    for (const Port& port : interface) {
      if (port.direction == Port::Direction::In) {
        names += (names.empty() ? "" : ", ") + port.name;
      }
    }
    return names.empty() ? "none" : names;
  }

  // The inputs of the mission, with what a start gives them.
  Scope begin(const std::vector<Port>& interface, const Ports& given) {
    strays(interface, given, "");
    Scope scope;
    for (const Port& port : interface) {
      const bool input = port.direction == Port::Direction::In;
      auto [bound, why] = bind(port, given);
      if (input && !why.empty()) {
        errors_.push_back(
            std::format("input '{}' {}", port.name,
                        bound ? why : "is required: it " + coerce(Value{}, port.type).error()));
      }
      scope.emplace(port.name, Given{.binding = std::move(bound), .input = input ? port.name : ""});
    }
    return scope;
  }

  // The ports of a subtree, with what a use gives them. `inputs` says which of it a start gave.
  Scope open(const std::vector<Port>& interface, const Ports& given, const std::string& where,
             const Inputs& inputs) {
    strays(interface, given, where);
    Scope scope;
    for (const Port& port : interface) {
      const auto from = inputs.find(port.name);
      const bool traced = from != inputs.end();
      auto [bound, why] = bind(port, given);
      if (!why.empty() && !traced) {  // else `trace` has said it
        errors_.push_back(std::format("{}port '{}' {}", where, port.name, why));
      }
      // One line for a value is enough, so one that is refused is traced no further.
      scope.emplace(port.name, Given{.binding = std::move(bound),
                                     .input = traced && why.empty() ? from->second : ""});
    }
    return scope;
  }

  void refuse_peer_names(const TreeDef& tree, const std::string& where) {
    const auto refuse = [this, &where](std::string_view kind, const std::string& name) {
      if (name.starts_with(kPeer)) {
        errors_.push_back(
            std::format("{}{} '{}' starts with '{}', which names a key of another robot", where,
                        kind, name, kPeer));
      }
    };
    for (const auto& [key, type] : tree.keys) {
      refuse("key", key);
    }
    for (const Port& port : tree.interface) {
      refuse("port", port.name);
    }
  }

  void reads(const NodeDef& node, std::set<std::string, std::less<>>& keys) const {
    for (const auto& [port, binding] : node.ports) {
      const auto* ref = std::get_if<Ref>(&binding);
      if (ref != nullptr && input(node, port) != nullptr) {
        keys.insert(ref->key);
      }
    }
    for (const NodeDef& child : node.children) {
      reads(child, keys);
    }
  }

  // Puts the subtree's root below the node that names it, with that node's bindings in the place of
  // the subtree's interface ports.
  void use(const TreeDef& subtree, NodeDef& call, const Inputs& inputs, std::size_t depth) {
    const std::string path = inside_ + std::to_string(call.id);
    const std::string where = named(path, call.type);
    if (const std::string_view refused = refusal(call); !refused.empty()) {
      errors_.push_back(where + std::string{refused});
      return;
    }
    refuse_peer_names(subtree, where);
    Scope scope = open(subtree.interface, call.ports, where, inputs);
    const std::string prefix = std::format("{}#{}.", tree_name(call.type), path);
    for (const auto& [key, type] : subtree.keys) {
      spend(prefix + key, size_of(type));
      if (!scope.emplace(key, Given{.binding = Ref{prefix + key}, .input = {}}).second ||
          !made_.keys.emplace(prefix + key, type).second) {
        errors_.push_back(
            std::format("{}key '{}' is also a port, or a key of the mission", where, key));
      }
    }
    std::set<std::string, std::less<>> read;
    reads(subtree.root, read);
    for (const Port& port : subtree.interface) {
      std::optional<Binding>& bound = scope.at(port.name).binding;
      if (port.direction == Port::Direction::Out && bound == Binding{Unbound{}} &&
          read.contains(port.name)) {
        spend(prefix + port.name, size_of(port.type));
        made_.keys.emplace(prefix + port.name, port.type);
        bound = Ref{prefix + port.name};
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
bool is_name(const std::string& text) {
  static const std::regex kName{"[A-Za-z0-9_-]{1,64}"};
  return std::regex_match(text, kName);
}
std::string from_hex(const std::string& digits) {
  std::string bytes;
  for (std::size_t at = 0; at < digits.size(); at += 2) {
    bytes += static_cast<char>(std::stoi(digits.substr(at, 2), nullptr, 16));
  }
  return bytes;
}
std::optional<PeerKey> peer_key(std::string_view name) {
  if (!name.starts_with(kPeer)) {
    return std::nullopt;
  }
  name.remove_prefix(kPeer.size());
  const std::size_t dot = name.find('.');
  if (dot == std::string_view::npos || !is_name(std::string{name.substr(0, dot)})) {
    return std::nullopt;
  }
  return PeerKey{.role = std::string{name.substr(0, dot)},
                 .key = std::string{name.substr(dot + 1)}};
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
      if (needed == nullptr) {
        continue;
      }
      const auto peer = peer_key(needed->key);
      const std::string& key = peer ? peer->key : needed->key;
      if (!world.contains(key)) {
        std::string& ports = wanted[key];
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
