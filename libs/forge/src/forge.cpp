#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

#include "poseidon/registry.hpp"
#include "poseidon/version.hpp"

namespace poseidon {

std::string_view version() { return POSEIDON_VERSION; }

namespace {
constexpr std::array<std::string_view, 5> kTypeNames{"bool", "int", "float", "string", "vec"};

// Rejects a default that the port could never hold, so the mistake surfaces at plugin load.
void check(const NodeManifest& manifest) {
  if (manifest.name.empty() || !manifest.make) {
    throw std::invalid_argument("node manifest needs a name and a factory");
  }
  for (const Port& port : manifest.ports) {
    const auto* literal = std::get_if<Value>(&port.fallback);
    if (literal != nullptr && !coerce(*literal, port.type)) {
      throw std::invalid_argument(manifest.name + "." + port.name + ": default is not a " +
                                  std::string{type_name(port.type)});
    }
  }
}
}  // namespace

std::string_view type_name(Type type) { return kTypeNames.at(std::to_underlying(type)); }

std::optional<Type> type_from_name(std::string_view name) {
  const auto* found = std::ranges::find(kTypeNames, name);
  if (found == kTypeNames.end()) {
    return std::nullopt;
  }
  return static_cast<Type>(found - kTypeNames.begin());
}

std::optional<Value> coerce(const Value& value, Type type) {
  if (type_of(value) == type) {
    return value;
  }
  if (const auto* integer = std::get_if<std::int64_t>(&value);
      integer != nullptr && type == Type::Float) {
    return static_cast<double>(*integer);
  }
  return std::nullopt;
}

void Registry::add(NodeManifest manifest) {
  check(manifest);
  if (find_node(manifest.name) != nullptr) {
    throw std::invalid_argument("node '" + manifest.name + "' is already registered");
  }
  nodes_.push_back(std::move(manifest));
}

void Registry::add(IoManifest manifest) {
  if (manifest.name.empty() || !manifest.make) {
    throw std::invalid_argument("io manifest needs a name and a factory");
  }
  if (std::ranges::contains(ios_, manifest.name, &IoManifest::name)) {
    throw std::invalid_argument("io '" + manifest.name + "' is already registered");
  }
  ios_.push_back(std::move(manifest));
}

const NodeManifest* Registry::find_node(std::string_view name) const {
  const auto found = std::ranges::find(nodes_, name, &NodeManifest::name);
  return found == nodes_.end() ? nullptr : &*found;
}

}  // namespace poseidon
