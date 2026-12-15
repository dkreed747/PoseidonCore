#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "poseidon/registry.hpp"
#include "poseidon/version.hpp"

namespace poseidon {

std::string_view version() { return POSEIDON_VERSION; }

namespace {
constexpr std::array<std::string_view, 5> kTypeNames{"bool", "int", "float", "string", "vec"};

void require(bool holds, const std::string& what) {
  if (!holds) {
    throw std::invalid_argument(what);
  }
}

// Each check rejects a manifest the engine could never use, so the mistake surfaces at load.
void check(const NodeManifest& manifest) {
  require(!manifest.name.empty() && manifest.make, "node manifest needs a name and a factory");
  std::set<std::string_view> names;
  for (const Port& port : manifest.ports) {
    const std::string where = manifest.name + "." + port.name;
    require(names.insert(port.name).second, where + ": duplicate port");
    if (const auto* literal = std::get_if<Value>(&port.fallback)) {
      const std::optional<Value> typed = coerce(*literal, port.type);
      require(typed.has_value(), where + ": default is not a " + std::string{type_name(port.type)});
      require(!typed || port.check == nullptr || port.check(*typed).empty(),
              where + ": default is not what the port's check takes");
    }
  }
}

void check(const IoManifest& manifest) {
  require(!manifest.name.empty() && manifest.make, "io manifest needs a name and a factory");
  std::set<std::string_view> names;
  for (const auto* keys : {&manifest.telemetry, &manifest.commands}) {
    for (const Key& key : *keys) {
      const std::string where = manifest.name + ": key '" + key.name + "'";
      require(names.insert(key.name).second, where + " is declared twice");
      require(key.max_age_s >= 0, where + " needs a max age of zero or more");  // false for NaN
      require(!key.failsafe || coerce(*key.failsafe, key.type).has_value(),
              where + " has a failsafe that is not a " + std::string{type_name(key.type)});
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
  require(find_node(manifest.name) == nullptr,
          "node '" + manifest.name + "' is already registered");
  nodes_.push_back(std::move(manifest));
}

void Registry::add(IoManifest manifest) {
  check(manifest);
  require(!std::ranges::contains(ios_, manifest.name, &IoManifest::name),
          "io '" + manifest.name + "' is already registered");
  ios_.push_back(std::move(manifest));
}

const NodeManifest* Registry::find_node(std::string_view name) const {
  const auto found = std::ranges::find(nodes_, name, &NodeManifest::name);
  return found == nodes_.end() ? nullptr : &*found;
}

}  // namespace poseidon
