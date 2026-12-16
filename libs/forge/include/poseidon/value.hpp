#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/export.hpp"

// The type system: one closed form for every value on the blackboard, in a tree and on the wire,
// and the description of what a port or key takes. A plugin author writes plain C++ types and one
// POSEIDON_STRUCT or POSEIDON_ENUM line each. The Core reads, checks and prints any plugin's
// value from its description alone.
namespace poseidon {

// What a port or a key takes. Compared by value: two structs are the same type when their names,
// field names and field types all match.
struct Type {
  enum class Kind : std::uint8_t {
    Bool,
    Int,
    Float,
    String,
    Id,        // a UUID
    Time,      // wall time
    Duration,  // a length of time
    Optional,  // of args[0]: that, or nothing
    List,      // of args[0]
    Struct,    // `name`, with fields `names` of types `args`
    Enum,      // `name`, one of `names`
    // A new kind goes here, at the end: the scalars' numbers are their places in Value.
  };
  using enum Kind;  // so Type::Float is a kind, and converts to the type

  // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions)
  Type(Kind kind, std::vector<Type> args = {}, std::string name = {},
       std::vector<std::string> names = {})
      : kind{kind}, args{std::move(args)}, name{std::move(name)}, names{std::move(names)} {}

  Kind kind;
  std::vector<Type> args;
  std::string name;  // of a struct or enum, as `namespace.Name`
  std::vector<std::string> names;
  bool operator==(const Type&) const = default;
};

struct Id {
  std::array<std::uint8_t, 16> bytes{};
  bool operator==(const Id&) const = default;
};
using Duration = std::chrono::nanoseconds;
using Time = std::chrono::sys_time<Duration>;

struct Value;
struct Field;
using List = std::vector<Value>;
using Record = std::vector<Field>;  // a struct's fields, in the order its type declares

// Convert<T> exists for every C++ type that has a Poseidon type: see the end of this file.
template <class T>
struct Convert;
template <class T>
concept Plain = requires { Convert<T>::type(); };

// One value of any type. Nothing (an empty optional) when default-made. An enum is held as its
// symbol's name, so a value explains itself without its type.
using Shapes = std::variant<std::monostate, bool, std::int64_t, double, std::string, Id, Time,
                            Duration, List, Record>;
template <class T, class Variant>
inline constexpr bool kHolds = false;
template <class T, class... Each>
inline constexpr bool kHolds<T, std::variant<Each...>> = (std::same_as<T, Each> || ...);
template <class T>
concept Shape = kHolds<T, Shapes>;

struct Value : Shapes {
  Value();
  // From one of the shapes, as it is.
  template <class T>
    requires Shape<std::remove_cvref_t<T>>
  Value(T&& shape);  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
  // From any other plain C++ value, by its Convert: a struct, an enum, a vector, an optional, a
  // number. A type with a description is always held as that says, whatever else it converts to.
  template <Plain T>
    requires(!Shape<T>)
  Value(const T& plain);    // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
  Value(const char* text);  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
};
// coerce relies on a scalar's alternative being its kind's number plus one.
static_assert(
    std::is_same_v<std::variant_alternative_t<std::to_underlying(Type::Duration) + 1, Shapes>,
                   Duration> &&
    std::is_same_v<std::variant_alternative_t<std::to_underlying(Type::Bool) + 1, Shapes>, bool>);
struct Field {
  std::string name;
  Value value;
  bool operator==(const Field&) const = default;
};

// Defined here, where a record's fields are a complete type.
inline Value::Value() = default;
template <class T>
  requires Shape<std::remove_cvref_t<T>>
Value::Value(T&& shape) : Shapes{std::forward<T>(shape)} {}
template <Plain T>
  requires(!Shape<T>)
Value::Value(const T& plain) : Shapes{Convert<T>::to(plain)} {}
inline Value::Value(const char* text) : Shapes{std::string{text}} {}

// bool, int, float, string, id, time, duration, optional<T>, list<T>, or a struct's or enum's name.
POSEIDON_FORGE_EXPORT std::string type_name(const Type& type);
// The types a file can name today: bool, int, float, string, and vec for list<float>. The rest
// get their spelling with build order 3 of ADR 0004.
POSEIDON_FORGE_EXPORT std::optional<Type> type_from_name(std::string_view name);
// What is wrong with a type a plugin or a file declared, or nothing.
POSEIDON_FORGE_EXPORT std::string_view malformed(const Type& type);

// The value as `type`, or nothing if it does not fit. An int fits a float, fields may come in any
// order, and a missing optional field is nothing. The result is in the type's own form, which is
// what the blackboard holds and a node reads. Nothing fits a malformed type.
POSEIDON_FORGE_EXPORT std::optional<Value> coerce(const Value& value, const Type& type);

template <Plain T>
Type type_of() {
  return Convert<T>::type();
}
// The plain C++ value. Throws when the value is not in T's form.
template <Plain T>
T from_value(const Value& value) {
  return Convert<T>::from(value);
}

// The old spelling of a list of floats. A position is [north, east, depth].
using Vec = std::vector<double>;

// ---- The conversions. Nothing below is for a plugin author to call. ----

template <class T, Type::Kind kind>
struct Same {
  static Type type() { return kind; }
  static Value to(const T& plain) { return Value{plain}; }
  static T from(const Value& value) { return std::get<T>(value); }
};
template <>
struct Convert<bool> : Same<bool, Type::Bool> {};
template <>
struct Convert<std::int64_t> : Same<std::int64_t, Type::Int> {};
template <>
struct Convert<double> : Same<double, Type::Float> {};
template <>
struct Convert<std::string> : Same<std::string, Type::String> {};
template <>
struct Convert<Id> : Same<Id, Type::Id> {};
template <>
struct Convert<Time> : Same<Time, Type::Time> {};
template <>
struct Convert<Duration> : Same<Duration, Type::Duration> {};

// Every other integer. A value out of range throws, in and out. A character is not a number:
// carry it as an int or a string.
template <class T>
concept Whole =
    std::integral<T> && !kHolds<T, std::variant<bool, char, wchar_t, char8_t, char16_t, char32_t>>;
template <Whole T>
struct Convert<T> {
  static Type type() { return Type::Int; }
  static Value to(T plain) { return fitted<std::int64_t>(plain); }
  static T from(const Value& value) { return fitted<T>(std::get<std::int64_t>(value)); }

 private:
  template <class To>
  static To fitted(auto whole) {
    if (!std::in_range<To>(whole)) {
      throw std::out_of_range("an int too large for where it goes");
    }
    return static_cast<To>(whole);
  }
};
template <>
struct Convert<float> {
  static Type type() { return Type::Float; }
  static Value to(float plain) { return double{plain}; }
  static float from(const Value& value) { return static_cast<float>(std::get<double>(value)); }
};
template <Plain T>
struct Convert<std::optional<T>> {
  static Type type() { return {Type::Optional, {type_of<T>()}}; }
  static Value to(const std::optional<T>& plain) { return plain ? Value{*plain} : Value{}; }
  static std::optional<T> from(const Value& value) {
    return value.index() == 0 ? std::nullopt : std::optional{from_value<T>(value)};
  }
};
template <Plain T>
struct Convert<std::vector<T>> {
  static Type type() { return {Type::List, {type_of<T>()}}; }
  static Value to(const std::vector<T>& plain) { return List(plain.begin(), plain.end()); }
  static std::vector<T> from(const Value& value) {
    std::vector<T> plain;
    for (const Value& item : std::get<List>(value)) {
      plain.push_back(from_value<T>(item));
    }
    return plain;
  }
};

// What POSEIDON_STRUCT and POSEIDON_ENUM leave behind: the type's name, the macro's list as
// written, and the members (pointers to a struct's fields, or an enum's values) in that order.
template <class Members>
struct Described {
  std::string_view name;
  std::string_view listed;
  Members members;
};
// "one, two" as {"one", "two"}.
POSEIDON_FORGE_EXPORT std::vector<std::string> split_names(std::string_view listed);

template <class T>
concept DescribedType = requires(const T* none) { poseidon_describe(none); };

template <DescribedType T>
  requires std::is_enum_v<T>
struct Convert<T> {
  static const std::vector<std::string>& names() {
    static const std::vector<std::string> kNames = split_names(poseidon_describe(none).listed);
    return kNames;
  }
  static Type type() {
    return {Type::Enum, {}, std::string{poseidon_describe(none).name}, names()};
  }
  static Value to(T plain) {
    const auto& values = poseidon_describe(none).members;
    const auto found = std::ranges::find(values, plain);
    if (found == values.end()) {
      throw std::out_of_range("a value its enum does not list");
    }
    return names()[static_cast<std::size_t>(found - values.begin())];
  }
  static T from(const Value& value) {
    const auto found = std::ranges::find(names(), std::get<std::string>(value));
    if (found == names().end()) {
      throw std::out_of_range("a symbol its enum does not list");
    }
    return poseidon_describe(none).members.at(static_cast<std::size_t>(found - names().begin()));
  }

 private:
  static constexpr const T* none = nullptr;
};

template <DescribedType T>
  requires std::is_class_v<T>
struct Convert<T> {
  static const std::vector<std::string>& names() {
    static const std::vector<std::string> kNames = split_names(poseidon_describe(none).listed);
    return kNames;
  }
  // A struct that holds itself, in a list or an optional, has no type: this throws.
  static Type type() {
    thread_local bool describing = false;
    if (describing) {
      throw std::logic_error(std::string{poseidon_describe(none).name} + " holds itself");
    }
    describing = true;
    try {
      Type type = std::apply(
          [](auto... member) {
            return Type{Type::Struct,
                        {type_of<std::remove_cvref_t<decltype(std::declval<T>().*member)>>()...},
                        std::string{poseidon_describe(none).name},
                        names()};
          },
          poseidon_describe(none).members);
      describing = false;
      return type;
    } catch (...) {
      describing = false;
      throw;
    }
  }
  static Value to(const T& plain) {
    Record record;
    record.reserve(names().size());
    std::apply(
        [&](auto... member) {
          (record.push_back({.name = names()[record.size()], .value = plain.*member}), ...);
        },
        poseidon_describe(none).members);
    return record;
  }
  static T from(const Value& value) {
    const auto& record = std::get<Record>(value);
    if (record.size() != names().size()) {
      throw std::invalid_argument("not a " + std::string{poseidon_describe(none).name});
    }
    T plain{};
    std::size_t next = 0;
    const auto read = [&](auto member) {
      const Field& field = record[next];
      if (field.name != names()[next++]) {
        throw std::invalid_argument("not a " + std::string{poseidon_describe(none).name});
      }
      plain.*member = from_value<std::remove_cvref_t<decltype(plain.*member)>>(field.value);
    };
    std::apply([&](auto... member) { (read(member), ...); }, poseidon_describe(none).members);
    return plain;
  }

 private:
  static constexpr const T* none = nullptr;
};

}  // namespace poseidon

// NOLINTBEGIN(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
// POSEIDON_EACH(prefix, a, b) is `prefix a, prefix b,` for up to 64 names.
#define POSEIDON_PARENS ()
#define POSEIDON_EXPAND(...) POSEIDON_EXPAND1(POSEIDON_EXPAND1(POSEIDON_EXPAND1(__VA_ARGS__)))
#define POSEIDON_EXPAND1(...) POSEIDON_EXPAND2(POSEIDON_EXPAND2(POSEIDON_EXPAND2(__VA_ARGS__)))
#define POSEIDON_EXPAND2(...) POSEIDON_EXPAND3(POSEIDON_EXPAND3(POSEIDON_EXPAND3(__VA_ARGS__)))
#define POSEIDON_EXPAND3(...) __VA_ARGS__
#define POSEIDON_EACH(prefix, ...) \
  __VA_OPT__(POSEIDON_EXPAND(POSEIDON_EACH_ONE(prefix, __VA_ARGS__)))
#define POSEIDON_EACH_ONE(prefix, first, ...) \
  prefix first, __VA_OPT__(POSEIDON_EACH_NEXT POSEIDON_PARENS(prefix, __VA_ARGS__))
#define POSEIDON_EACH_NEXT() POSEIDON_EACH_ONE

// Gives a plain struct a Poseidon type: its name as `namespace.Name`, then every field to carry.
// A field left out is not carried: it comes back as the struct's default.
// Write it after the struct, in the struct's namespace:
//   struct Waypoint { Point at; double radius; };
//   POSEIDON_STRUCT(Waypoint, "nav.Waypoint", at, radius)
#define POSEIDON_STRUCT(T, name, ...)                                                             \
  [[maybe_unused]] constexpr auto poseidon_describe(const T* /*none*/) {                          \
    return poseidon::Described{name, #__VA_ARGS__, std::tuple{POSEIDON_EACH(&T::, __VA_ARGS__)}}; \
  }
// The same for an enum, then every value:
//   enum class Gait { Walk, Run };
//   POSEIDON_ENUM(Gait, "nav.Gait", Walk, Run)
#define POSEIDON_ENUM(T, name, ...)                                                              \
  [[maybe_unused]] constexpr auto poseidon_describe(const T* /*none*/) {                         \
    return poseidon::Described{name, #__VA_ARGS__, std::array{POSEIDON_EACH(T::, __VA_ARGS__)}}; \
  }
// NOLINTEND(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
