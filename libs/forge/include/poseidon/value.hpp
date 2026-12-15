#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/export.hpp"

namespace poseidon {

// The closed set of types a port or blackboard key can have. Order matches Value's alternatives.
enum class Type : std::uint8_t { Bool, Int, Float, String, Vec };

// Vec is list<float>: a position [north, east, depth], a polygon as flat pairs, and so on.
using Vec = std::vector<double>;
using Value = std::variant<bool, std::int64_t, double, std::string, Vec>;

// type_of relies on the two orders matching.
template <Type type, class T>
inline constexpr bool kTypeHolds =
    std::is_same_v<std::variant_alternative_t<std::to_underlying(type), Value>, T>;
static_assert(kTypeHolds<Type::Bool, bool> && kTypeHolds<Type::Int, std::int64_t> &&
              kTypeHolds<Type::Float, double> && kTypeHolds<Type::String, std::string> &&
              kTypeHolds<Type::Vec, Vec>);

inline Type type_of(const Value& value) { return static_cast<Type>(value.index()); }

// The name used in YAML and the catalog: bool, int, float, string, vec.
POSEIDON_FORGE_EXPORT std::string_view type_name(Type type);
POSEIDON_FORGE_EXPORT std::optional<Type> type_from_name(std::string_view name);

// The value as `type`, or nothing if it does not fit. The only conversion is int to float.
POSEIDON_FORGE_EXPORT std::optional<Value> coerce(const Value& value, Type type);

}  // namespace poseidon
