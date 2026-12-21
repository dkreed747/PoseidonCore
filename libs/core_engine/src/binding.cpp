#include <format>
#include <utility>

#include "poseidon/core/engine/tree.hpp"

namespace poseidon {

std::expected<Binding, std::string> fit_binding(const Port& port, const Binding& binding,
                                                const Type* key) {
  const bool input = port.direction == Port::Direction::In;
  const bool optional = port.type.kind == Type::Optional;
  if (const auto* literal = std::get_if<Value>(&binding)) {
    if (!input) {
      return std::unexpected{"is an output and cannot take a literal"};
    }
    auto typed = coerce(*literal, port.type);
    if (!typed) {
      return std::unexpected{std::move(typed.error())};
    }
    if (const std::string_view wanted = unmet(port, *typed); !wanted.empty()) {
      return std::unexpected{std::format("must be {}", wanted)};
    }
    return *std::move(typed);
  }
  if (const auto* ref = std::get_if<Ref>(&binding)) {
    if (key == nullptr) {
      return std::unexpected{std::format("needs key '{}', which nothing declares", ref->key)};
    }
    // An optional input also takes a key of its item, and reads nothing while that has no value.
    if (port.type != *key && !(input && optional && port.type.item.front() == *key)) {
      return std::unexpected{std::format("is a {} but key '{}' is a {}", type_name(port.type),
                                         ref->key, type_name(*key))};
    }
    return binding;
  }
  if (input && !optional) {
    return std::unexpected{"is required"};
  }
  return binding;  // an optional reads nothing, and an output is discarded
}

}  // namespace poseidon
