#include <algorithm>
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
    if (port.type != *key && !(input && optional && port.type.item.front() == *key)) {
      return std::unexpected{std::format("is a {} but key '{}' is a {}", type_name(port.type),
                                         ref->key, type_name(*key))};
    }
    return binding;
  }
  if (input && !optional) {
    return std::unexpected{"is required"};
  }
  return binding;
}

std::string unknown_ports(std::string_view kind,
                          const std::map<std::string, Binding, std::less<>>& given,
                          const std::vector<Port>& ports) {
  std::string unknown;
  for (const auto& [name, binding] : given) {
    if (!std::ranges::contains(ports, name, &Port::name)) {
      unknown += std::format("{}'{}'", unknown.empty() ? "" : ", ", name);
    }
  }
  if (unknown.empty()) {
    return "";
  }
  std::string names;
  std::size_t on_keys = 0;
  for (const Port& port : ports) {
    if (std::holds_alternative<Ref>(port.fallback)) {
      ++on_keys;
    } else {
      names += (names.empty() ? "" : ", ") + port.name;
    }
  }
  if (on_keys > 0) {
    names += std::format("{}{} that default{} to a key", names.empty() ? "" : ", and ", on_keys,
                         on_keys == 1 ? "s" : "");
  }
  return std::format("no {} {}, only: {}", kind, unknown, names.empty() ? "none" : names);
}

}  // namespace poseidon
