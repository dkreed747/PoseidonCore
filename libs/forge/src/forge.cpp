#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/version.hpp"

namespace poseidon {

std::string_view version() { return POSEIDON_VERSION; }

namespace {
// In the order of Type::Kind.
constexpr std::array<std::string_view, 9> kKindNames{"bool", "int",      "float",    "string", "id",
                                                     "time", "duration", "optional", "list"};

// Letters, digits and underscores, not starting with a digit.
bool identifier(std::string_view name) {
  constexpr std::string_view kDigits = "0123456789";
  constexpr std::string_view kLetters =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
  return !name.empty() && !kDigits.contains(name.front()) &&
         name.find_first_not_of(kLetters) == std::string_view::npos;
}
// `namespace.Name`: two identifiers or more, joined by dots.
bool qualified(std::string_view name) {
  const std::size_t dot = name.find('.');
  return dot != std::string_view::npos &&
         std::ranges::all_of(std::views::split(name, '.'),
                             [](auto part) { return identifier(std::string_view{part}); });
}
// Identifiers, each once only.
bool distinct(std::vector<std::string> names) {
  std::ranges::sort(names);
  return std::ranges::adjacent_find(names) == names.end() && std::ranges::all_of(names, identifier);
}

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
    require(malformed(port.type).empty(), where + ": " + std::string{malformed(port.type)});
    if (const auto* literal = std::get_if<Value>(&port.fallback)) {
      const std::optional<Value> typed = coerce(*literal, port.type);
      require(typed.has_value(), where + ": default is not a " + type_name(port.type));
      const std::string_view wanted = typed ? unmet(port, *typed) : "";
      require(wanted.empty(), where + ": default must be " + std::string{wanted});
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
      require(malformed(key.type).empty(), where + ": " + std::string{malformed(key.type)});
      require(key.max_age_s >= 0, where + " needs a max age of zero or more");  // false for NaN
      require(!key.failsafe || coerce(*key.failsafe, key.type).has_value(),
              where + " has a failsafe that is not a " + type_name(key.type));
    }
  }
}
}  // namespace

std::string type_name(const Type& type) {
  if (type.kind == Type::Struct || type.kind == Type::Enum) {
    return type.name;
  }
  const std::string kind{kKindNames.at(std::to_underlying(type.kind))};
  return type.args.empty() ? kind : kind + "<" + type_name(type.args.front()) + ">";
}

std::optional<Type> type_from_name(std::string_view name) {
  if (name == "vec") {
    return type_of<Vec>();
  }
  const auto* found = std::ranges::find(kKindNames, name);
  if (found - kKindNames.begin() > std::to_underlying(Type::String)) {
    return std::nullopt;
  }
  return static_cast<Type::Kind>(found - kKindNames.begin());
}

std::string_view shape_name(const Value& value) {
  static constexpr std::array<std::string_view, 10> kShapes{
      "nothing", "a bool", "an int",     "a float", "a string",
      "an id",   "a time", "a duration", "a list",  "a struct"};
  return kShapes.at(value.index());
}

std::string_view malformed(const Type& type) {
  const bool named = type.kind == Type::Struct || type.kind == Type::Enum;
  const bool wraps = type.kind == Type::Optional || type.kind == Type::List;
  if (named ? !qualified(type.name) : !type.name.empty()) {
    return "a struct or enum, and nothing else, is named `namespace.Name`";
  }
  const std::size_t fields = type.kind == Type::Struct ? type.names.size() : 0;
  if (type.args.size() != (wraps ? 1 : fields)) {
    return "an optional and a list wrap one type, a struct has one per field";
  }
  if (type.names.empty() ? named : !named || !distinct(type.names)) {
    return "a struct needs fields and an enum symbols, each an identifier, once";
  }
  if (type.kind == Type::Optional && type.args.front().kind == Type::Optional) {
    return "an optional of an optional is an optional";
  }
  for (const Type& arg : type.args) {
    if (const std::string_view wrong = malformed(arg); !wrong.empty()) {
      return wrong;
    }
  }
  return "";
}

std::vector<std::string> detail::split_names(std::string_view listed) {
  std::vector<std::string> names;
  for (const auto part : std::views::split(listed, ',')) {
    const std::string_view name{part};
    const std::size_t from = name.find_first_not_of(' ');
    names.emplace_back(name.substr(from, name.find_last_not_of(' ') + 1 - from));
  }
  return names;
}

std::string detail::in_field(std::string_view name, std::string_view what) {
  constexpr std::string_view kInner = "field '";
  return what.starts_with(kInner) ? std::format("field '{}.{}", name, what.substr(kInner.size()))
                                  : std::format("field '{}' {}", name, what);
}

namespace {
std::optional<Value> coerce(const List& list, const Type& item) {
  List typed;
  for (const Value& each : list) {
    std::optional<Value> fitted = coerce(each, item);
    if (!fitted) {
      return std::nullopt;
    }
    typed.push_back(*std::move(fitted));
  }
  return typed;
}
std::optional<Value> coerce(const Record& record, const Type& type) {
  Record typed;
  std::size_t used = 0;
  for (std::size_t at = 0; at < type.names.size(); ++at) {
    const auto found = std::ranges::find(record, type.names[at], &Field::name);
    used += found == record.end() ? 0 : 1;
    std::optional<Value> value =
        coerce(found == record.end() ? Value{} : found->value, type.args[at]);
    if (!value) {
      return std::nullopt;
    }
    typed.push_back({.name = type.names[at], .value = *std::move(value)});
  }
  // Every field given is one the type has. The type's names are distinct, so none came twice
  // unless the record is longer than what was used.
  return used == record.size() ? std::optional<Value>{std::move(typed)} : std::nullopt;
}
}  // namespace

std::optional<Value> coerce(const Value& value, const Type& type) {
  const bool wraps = type.kind == Type::Optional || type.kind == Type::List;
  if (type.args.size() != (wraps ? 1 : type.names.size()) && type.kind != Type::Enum) {
    return std::nullopt;  // malformed
  }
  switch (type.kind) {
    case Type::Float:
      if (const auto* whole = std::get_if<std::int64_t>(&value)) {
        return static_cast<double>(*whole);
      }
      break;
    case Type::Optional:
      return value.index() == 0 ? value : coerce(value, type.args.front());
    case Type::List:
      if (const auto* list = std::get_if<List>(&value)) {
        return coerce(*list, type.args.front());
      }
      return std::nullopt;
    case Type::Struct:
      if (const auto* record = std::get_if<Record>(&value)) {
        return coerce(*record, type);
      }
      return std::nullopt;
    case Type::Enum:
      if (const auto* symbol = std::get_if<std::string>(&value)) {
        return std::ranges::contains(type.names, *symbol) ? std::optional{value} : std::nullopt;
      }
      return std::nullopt;
    default:
      break;
  }
  // A scalar is held as the alternative after monostate, in the order of Type::Kind.
  return value.index() == std::to_underlying(type.kind) + 1U ? std::optional{value} : std::nullopt;
}

namespace {
using Types = std::map<std::string, Type, std::less<>>;

// Adds the structs and enums a type uses. One name is one description, whoever declares it.
void learn(Types& types, const Type& type) {
  if (!type.name.empty()) {
    require(types.emplace(type.name, type).first->second == type,
            "type '" + type.name + "' is already registered by another plugin with other fields");
  }
  for (const Type& arg : type.args) {
    learn(types, arg);
  }
}
}  // namespace

void Registry::add(NodeManifest manifest) {
  check(manifest);
  require(find_node(manifest.name) == nullptr,
          "node '" + manifest.name + "' is already registered");
  Types types = types_;
  for (const Port& port : manifest.ports) {
    learn(types, port.type);
  }
  nodes_.push_back(std::move(manifest));
  types_ = std::move(types);
}

void Registry::add(IoManifest manifest) {
  check(manifest);
  require(!std::ranges::contains(ios_, manifest.name, &IoManifest::name),
          "io '" + manifest.name + "' is already registered");
  Types types = types_;
  for (const auto* keys : {&manifest.telemetry, &manifest.commands}) {
    for (const Key& key : *keys) {
      learn(types, key.type);
    }
  }
  ios_.push_back(std::move(manifest));
  types_ = std::move(types);
}

std::string_view unmet(const Port& port, const Value& value) {
  if (port.check == nullptr || value.index() == 0) {
    return "";
  }
  try {
    return port.check(value);
  } catch (const std::exception&) {
    return "a value its check can read: the check threw";
  }
}

const NodeManifest* Registry::find_node(std::string_view name) const {
  const auto found = std::ranges::find(nodes_, name, &NodeManifest::name);
  return found == nodes_.end() ? nullptr : &*found;
}

}  // namespace poseidon
