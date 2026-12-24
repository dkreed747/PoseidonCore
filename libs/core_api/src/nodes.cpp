#include "poseidon/core/api/nodes.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/triton/values.hpp"

namespace poseidon::api {

void show(msg::PortSpec& sent, const Port& port) {
  sent.set_name(port.name);
  sent.set_direction(port.direction == Port::Direction::In ? msg::PORT_DIRECTION_INPUT
                                                           : msg::PORT_DIRECTION_OUTPUT);
  sent.set_description(port.description);
  triton::to_wire(port.type, *sent.mutable_type());
  if (const auto* key = std::get_if<Ref>(&port.fallback)) {
    sent.set_default_key(key->key);
  } else if (const auto* value = std::get_if<Value>(&port.fallback)) {
    if (const auto whole = coerce(*value, port.type)) {
      triton::to_wire(*whole, port.type, *sent.mutable_default_value());
    }
  }
}

msg::NodeStatus shown(std::optional<Status> status) {
  static constexpr std::array kInOrderOfStatus{msg::NODE_STATUS_SUCCESS, msg::NODE_STATUS_FAILURE,
                                               msg::NODE_STATUS_RUNNING};
  return status ? kInOrderOfStatus.at(std::to_underlying(*status)) : msg::NODE_STATUS_IDLE;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
const Type* Nodes::type(const std::string& node, const std::string& port) const {
  const std::vector<Port>* ports = nullptr;
  if (const NodeManifest* made = registry_->find_node(node)) {
    ports = &made->ports;
  } else if (const TreeDef* saved = library_->find(node)) {
    ports = &saved->interface;
  }
  if (ports != nullptr) {
    if (const auto found = std::ranges::find(*ports, port, &Port::name); found != ports->end()) {
      return &found->type;
    }
  }
  return nullptr;
}

std::expected<Binding, std::string> Nodes::read(const std::string& node,
                                                const msg::PortBinding& sent) const {
  if (!sent.has_literal()) {
    return sent.has_key() ? Binding{Ref{.key = sent.key()}} : Binding{};
  }
  return read(node, sent.port(), sent.literal()).transform_error([&sent](const std::string& why) {
    return std::format("port '{}' {}", sent.port(), why);
  });
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::expected<Value, std::string> Nodes::read(const std::string& node, const std::string& port,
                                              const msg::Value& sent) const {
  const Type* wanted = type(node, port);
  if (wanted == nullptr) {
    return Value{};
  }
  auto value = triton::from_wire(sent, *wanted);
  if (!value) {
    return std::unexpected{std::move(value.error())};
  }
  // As its port holds it, with every field: what it is counted as. One that does not fit is the
  // compiler's to refuse.
  auto whole = coerce(*value, *wanted);
  return whole ? *std::move(whole) : *std::move(value);
}

std::expected<NodeDef, std::string> Nodes::read(const msg::NodeDefinition& sent) const {
  if (sent.type().size() > kMaxType) {
    return std::unexpected{std::format("a node's type is longer than {} bytes", kMaxType)};
  }
  NodeDef node{.type = sent.type(), .ports = {}, .children = {}};
  for (const msg::PortBinding& port : sent.ports()) {
    auto binding = read(sent.type(), port);
    if (!binding) {
      return std::unexpected{std::move(binding).error()};
    }
    node.ports.insert_or_assign(port.port(), *std::move(binding));
  }
  for (const msg::NodeDefinition& below : sent.children()) {
    auto child = read(below);
    if (!child) {
      return child;
    }
    node.children.push_back(*std::move(child));
  }
  return node;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void Nodes::show(msg::Value& sent, const std::string& node, const std::string& port,
                 const Value& value) const {
  const Type* wanted = type(node, port);
  if (wanted == nullptr) {
    return;  // sent as nothing
  }
  if (const auto fitted = coerce(value, *wanted)) {
    triton::to_wire(*fitted, *wanted, sent);
  } else {
    sent.set_string_value(to_text(value));
  }
}

void Nodes::show(msg::NodeDefinition& sent, const NodeDef& node, const std::string& inside) const {
  sent.set_path(inside + std::to_string(node.id));
  sent.set_type(node.type);
  for (const auto& [name, binding] : node.ports) {
    msg::PortBinding& port = *sent.add_ports();
    port.set_port(name);
    if (const auto* ref = std::get_if<Ref>(&binding)) {
      port.set_key(ref->key);
    } else if (const auto* value = std::get_if<Value>(&binding)) {
      show(*port.mutable_literal(), node.type, name, *value);
    }
  }
  for (const NodeDef& child : node.children) {
    show(*sent.add_children(), child, node.subtree ? sent.path() + "/" : inside);
  }
}

}  // namespace poseidon::api
