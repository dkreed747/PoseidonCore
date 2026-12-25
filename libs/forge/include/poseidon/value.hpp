#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <map>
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
// and the description of what a port or key takes. The Core reads, checks and prints any plugin's
// value from its description alone.
//
// For a plugin author: write plain C++ types, and one line after each struct or enum.
//   struct Waypoint { Point at; double radius = 5; std::optional<std::string> note; };
//   POSEIDON_STRUCT(Waypoint, "example.Waypoint", at, radius, note)
//   enum class Gait { Walk, Run };
//   POSEIDON_ENUM(Gait, "example.Gait", Walk, Run)
// - The line goes at namespace scope, in the type's own namespace. Not inside a class.
// - The struct is default-constructible, with public fields that are not const. A base class's
//   fields are listed like its own, and a base class has no constructor.
// - A field is bool, an integer, float or double, std::string, Id, Time, Duration, a struct or
//   enum with its own line, or a std::optional or std::vector of those. A mission that writes an
//   integer too large for the C++ one is refused when it compiles.
// - A value from a file or a client may leave fields out. Each takes its C++ default, as in
//   `Waypoint{.at = ...}`: radius is 5 and note is empty. The defaults are part of the type, so
//   an enum field's default is a value its line lists: `Gait gait = Gait::Walk;`.
// - A number that must be written has "not a number" as its default:
//   `double latitude = std::numeric_limits<double>::quiet_NaN();`. A value that leaves it out is
//   refused: "field 'latitude' is required". One that may be missing is a std::optional.
// - A number that needs few decimals says so on a line of its own, and takes fewer bytes on a link
//   to another robot: `POSEIDON_DECIMALS(Waypoint, radius, 2)`.
// Then a port carries it: `In<Waypoint> target{this, "target", "Where to go"};` in a node class,
// read in a tick as `target(ctx)`. See node.hpp.
namespace poseidon {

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

namespace detail {
// Convert<T> exists for every C++ type that has a Poseidon type: see the end of this file.
template <class T>
struct Convert;
using Shapes = std::variant<std::monostate, bool, std::int64_t, double, std::string, Id, Time,
                            Duration, List, Record>;
template <class T, class Variant>
inline constexpr bool kHolds = false;
template <class T, class... Each>
inline constexpr bool kHolds<T, std::variant<Each...>> = (std::same_as<T, Each> || ...);
template <class T>
concept Shape = kHolds<T, Shapes>;
}  // namespace detail

// A C++ type that has a Poseidon type.
template <class T>
concept Plain = requires { detail::Convert<T>::type(); };
// What to do about a type that is not, for the compiler to print. A static_assert takes a literal.
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define POSEIDON_NOT_PLAIN                                                                       \
  "This type has no Poseidon type. A struct or enum needs POSEIDON_STRUCT(T, \"ns.Name\", ...) " \
  "or POSEIDON_ENUM after it, at namespace scope, in its own namespace. See the top of value.hpp."

// One value of any type. Nothing (an empty optional) when default-made. In memory a struct is its
// fields by name and an enum is its symbol's name, so a value explains itself without its type.
struct Value : detail::Shapes {
  Value();
  // From one of the shapes, as it is.
  template <class T>
    requires detail::Shape<std::remove_cvref_t<T>>
  Value(T&& shape);  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
  // From any other plain C++ value, by its Convert: a struct, an enum, a vector, an optional, a
  // number. A type with a description is always held as that says, whatever else it converts to.
  template <Plain T>
    requires(!detail::Shape<T>)
  Value(const T& plain);    // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
  Value(const char* text);  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
  Value(std::nullptr_t) = delete;
};
struct Field {
  std::string name;
  Value value;
  bool operator==(const Field&) const = default;
};

struct FieldSpec;

// What a port or a key takes. Compared by value: two structs are the same type when their names,
// field names, field types, field defaults and field decimals all match. An int is an int whatever
// its range, so an `In<int>` binds to any int key.
struct Type {
  enum class Kind : std::uint8_t {
    Bool,
    Int,
    Float,
    String,
    Id,        // a UUID
    Time,      // wall time
    Duration,  // a length of time
    Optional,  // of `item`: that, or nothing
    List,      // of `item`
    Struct,    // `name`, with `fields`
    Enum,      // `name`, one of `symbols`
    // A new kind goes here, at the end: the scalars' numbers are their places in Value.
  };
  using enum Kind;  // so Type::Float is a kind, and converts to the type

  // A scalar is its kind.
  Type(Kind kind);  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
  // An optional or a list is its kind and what it wraps: `{Type::List, Type::Int}`.
  Type(Kind kind, Type item);
  static Type structure(std::string name, std::vector<FieldSpec> fields);
  static Type enumeration(std::string name, std::vector<std::string> symbols);

  Kind kind;
  std::vector<Type> item;            // of an optional or a list: the one type it wraps
  std::string name;                  // of a struct or enum, as `namespace.Name`
  std::vector<FieldSpec> fields;     // of a struct, in order
  std::vector<std::string> symbols;  // of an enum, in order
  // Of an int: what its C++ integer holds, which is what coerce lets through.
  std::int64_t least = std::numeric_limits<std::int64_t>::min();
  std::int64_t most = std::numeric_limits<std::int64_t>::max();
  POSEIDON_FORGE_EXPORT bool operator==(const Type& other) const;
};
// One field of a struct's type.
struct FieldSpec {
  std::string name;
  Type type;
  // What the field is in a value that leaves it out, in the field's own form. From the C++ struct,
  // it is what `T{}` holds.
  Value fallback;
  // How many decimals another robot gets of a float, or of the floats in an optional or a list.
  // Nothing: all that a double holds. On its own robot a value always keeps them all.
  std::optional<std::uint8_t> decimals = std::nullopt;
  // Fallbacks are compared as text, so a field that defaults to NaN is still the same field.
  POSEIDON_FORGE_EXPORT bool operator==(const FieldSpec& other) const;
};
// The most decimals that POSEIDON_DECIMALS takes: a double holds no more.
inline constexpr int kMostDecimals = 15;
// Defined here, where a struct's field is a complete type.
inline Type::Type(Kind kind) : kind{kind} {}
inline Type::Type(Kind kind, Type item) : kind{kind} { this->item.push_back(std::move(item)); }
inline Type Type::structure(std::string name, std::vector<FieldSpec> fields) {
  Type type = Struct;
  type.name = std::move(name);
  type.fields = std::move(fields);
  return type;
}
inline Type Type::enumeration(std::string name, std::vector<std::string> symbols) {
  Type type = Enum;
  type.name = std::move(name);
  type.symbols = std::move(symbols);
  return type;
}

// coerce relies on a scalar's alternative being its kind's number plus one.
static_assert(
    std::is_same_v<
        std::variant_alternative_t<std::to_underlying(Type::Duration) + 1, detail::Shapes>,
        Duration> &&
    std::is_same_v<std::variant_alternative_t<std::to_underlying(Type::Bool) + 1, detail::Shapes>,
                   bool>);
// Defined here, where a record's fields are a complete type.
inline Value::Value() = default;
template <class T>
  requires detail::Shape<std::remove_cvref_t<T>>
Value::Value(T&& shape) : detail::Shapes{std::forward<T>(shape)} {}
template <Plain T>
  requires(!detail::Shape<T>)
Value::Value(const T& plain) : detail::Shapes{detail::Convert<T>::to(plain)} {}
inline Value::Value(const char* text) : detail::Shapes{std::string{text}} {}

// bool, int, float, string, id, time, duration, optional<T>, list<T>, or a struct's or enum's name.
POSEIDON_FORGE_EXPORT std::string type_name(const Type& type);
// Every struct and enum the Core knows, by name: Registry::types().
using TypeTable = std::map<std::string, Type, std::less<>>;
// The type that type_name spells so, or nothing: a scalar, `optional<T>`, `list<T>`, or a struct
// or enum of `types` by its name.
POSEIDON_FORGE_EXPORT std::optional<Type> type_from_name(std::string_view name,
                                                         const TypeTable& types);
// One hash for a whole table: of every description, in name order, each ended by a line feed. A
// client that kept the catalog asks only for this to know whether it still holds.
POSEIDON_FORGE_EXPORT std::uint64_t type_hash(const TypeTable& types);
// What is wrong with a type a plugin or a file declared, or nothing.
POSEIDON_FORGE_EXPORT std::string_view malformed(const Type& type);

// The value as `type`, or why it does not fit, in words that follow the name of what held it:
// "field 'at.x' holds a string, not the float wanted". An int fits a float, and an int type only
// within its range. A struct's fields may come in any order and one left out takes the type's
// default, or is refused where that is not a number, and an id, a time or a duration may come as
// its text. The result is in the type's own form, which is what the blackboard holds and a node
// reads. Nothing fits a list or an optional of no type. A value moved in is fitted in place: one
// that already is in the type's form, as every value made from a C++ one is, is checked and not
// copied.
POSEIDON_FORGE_EXPORT std::expected<Value, std::string> coerce(Value value, const Type& type);

// A value on one line, as a mission file writes it: true, 3, 1.5, "text", [1, 2], {x: 1.0},
// ~ for nothing. An id is 8-4-4-4-12 hex digits, a time is UTC as 2026-12-16T05:19:17Z with up to
// nine decimals of a second, a duration is a whole count and a unit: 90s, 1500ms. The units are
// ns, us, ms, s, min and h. coerce reads those three back from a string, every one that a Time
// or a Duration can hold. A float is the shortest text that reads back the same, as std::format
// writes it (1e+06, not 1000000.0). A string escapes only " \ and line ends and tabs, and one that
// starts with $ is written $$, as "$x" names a key.
POSEIDON_FORGE_EXPORT std::string to_text(const Value& value);
// Text goes to a client and to the disk as UTF-8, so a State that holds other text is not saved.
POSEIDON_FORGE_EXPORT bool is_utf8(std::string_view text);

// A type's identity beside its name: a hash of its whole description, which is its name, its
// fields or symbols in order, their types, defaults and decimals, and the same of every struct and
// enum inside it. Two plugins, or two Cores, mean the same type when name and hash agree. It is
// FNV-1a, 64 bits, over the text described() gives. Another language computes the same hash only
// if it spells a default as to_text does, floats above all.
POSEIDON_FORGE_EXPORT std::uint64_t type_hash(const Type& type);
// What type_hash hashes: `list<float>`, `example.Gait(Walk,Run)`,
// `example.Waypoint{at:example.Point{x:float=0.0,...}={...},radius:float.2=5.0}`, where the 2 is
// the field's decimals, if it has them.
POSEIDON_FORGE_EXPORT std::string described(const Type& type);

// What a value is, in a word: nothing, a bool, an int, a float, a string, a list, a struct.
POSEIDON_FORGE_EXPORT std::string_view shape_name(const Value& value);

template <class T>
Type type_of() {
  static_assert(Plain<T>, POSEIDON_NOT_PLAIN);
  return detail::Convert<T>::type();
}
// The plain C++ value. Throws, with words that follow the name of what held the value, when it
// is not in T's form: "holds a float, not the int wanted". Inside a struct it names the field:
// "field 'at.x' holds a string, not the float wanted".
template <class T>
T from_value(const Value& value) {
  static_assert(Plain<T>, POSEIDON_NOT_PLAIN);
  try {
    return detail::Convert<T>::from(value);
  } catch (const std::bad_variant_access&) {
    throw std::invalid_argument("holds " + std::string{shape_name(value)} + ", not the " +
                                type_name(type_of<T>()) + " wanted");
  }
}

// ---- The conversions. Nothing below is for a plugin author to call. ----
namespace detail {

// "one, two" as {"one", "two"}.
POSEIDON_FORGE_EXPORT std::vector<std::string> split_names(std::string_view listed);
// A refusal one field further out: "field 'at' holds ...", and around that "field 'leg.at' holds
// ...". An item of a list is named by its place: "field 'route[2].x' holds ...".
POSEIDON_FORGE_EXPORT std::string in_field(std::string_view name, std::string_view what);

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

// "holds 300, not an int from 0 to 255".
POSEIDON_FORGE_EXPORT std::string out_of_range(std::int64_t held, const Type& type);

// Every other integer. A value out of range throws, in and out. A character is not a number:
// carry it as an int or a string.
template <class T>
concept Whole =
    std::integral<T> && !kHolds<T, std::variant<bool, char, wchar_t, char8_t, char16_t, char32_t>>;
template <Whole T>
struct Convert<T> {
  static Type type() {
    using Limits = std::numeric_limits<T>;
    Type type = Type::Int;
    type.least = Limits::min();
    type.most = std::in_range<std::int64_t>(Limits::max()) ? Limits::max() : type.most;
    return type;
  }
  static Value to(T plain) {
    if (!std::in_range<std::int64_t>(plain)) {
      throw std::out_of_range("holds an int too large for a value, which has 64 bits and a sign");
    }
    return static_cast<std::int64_t>(plain);
  }
  static T from(const Value& value) {
    const auto whole = std::get<std::int64_t>(value);
    if (!std::in_range<T>(whole)) {
      throw std::out_of_range(out_of_range(whole, type()));
    }
    return static_cast<T>(whole);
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
  static Type type() { return {Type::Optional, type_of<T>()}; }
  static Value to(const std::optional<T>& plain) { return plain ? Value{*plain} : Value{}; }
  static std::optional<T> from(const Value& value) {
    return value.index() == 0 ? std::nullopt : std::optional{from_value<T>(value)};
  }
};
template <Plain T>
struct Convert<std::vector<T>> {
  static Type type() { return {Type::List, type_of<T>()}; }
  static Value to(const std::vector<T>& plain) { return List(plain.begin(), plain.end()); }
  static std::vector<T> from(const Value& value) {
    std::vector<T> plain;
    for (const Value& item : std::get<List>(value)) {
      try {
        plain.push_back(from_value<T>(item));
      } catch (const std::exception& error) {
        throw std::invalid_argument(in_field(std::format("[{}]", plain.size()), error.what()));
      }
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

template <class T>
concept DescribedType = requires(const T* none) { poseidon_describe(none); };

// How many names a macro's list holds, or 0 when one of them is empty.
constexpr std::size_t listed(std::string_view list) {
  std::size_t count = 0;
  for (bool more = true; more; ++count) {
    const std::string_view name = list.substr(0, list.find(','));
    if (name.find_first_not_of(' ') == std::string_view::npos) {
      return 0;
    }
    more = name.size() < list.size();
    list.remove_prefix(more ? name.size() + 1 : 0);
  }
  return count;
}
// How many fields an aggregate has, its base classes' among them: the values that initialise it,
// but for those that an empty base class takes. A value stands for any one field or empty base
// class, and never for a base class with fields, whose fields are counted one by one.
template <class T>
struct AnyField {
  template <class Field>
    requires(!std::is_base_of_v<Field, T>)
  operator Field() const;  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
};
template <class T>
struct EmptyBase {
  template <class Base>
    requires(std::is_base_of_v<Base, T> && std::is_empty_v<Base>)
  operator Base() const;  // NOLINT(google-explicit-constructor,hicpp-explicit-conversions)
};
// T is `Of` or one of its base classes, and is counted as it is inside `Of`: a field in it of the
// type of any base class of `Of` is counted by its own fields too.
template <class T, class Of = T, class... Given>
constexpr std::size_t fields() {
  if constexpr (requires { T{Given{}..., AnyField<Of>{}}; }) {
    return 1 + fields<T, Of, Given..., AnyField<Of>>();
  } else if constexpr (requires { T{Given{}..., EmptyBase<Of>{}}; }) {
    return fields<T, Of, Given..., EmptyBase<Of>>();
  } else {
    return 0;
  }
}
template <class Class, class Field>
Field field_of(Field Class::* member);
template <class... Member>
constexpr bool all_plain(const std::tuple<Member...>& /*members*/) {
  return (Plain<decltype(field_of(std::declval<Member>()))> && ...);
}
// How many of fields<T>() one field of T is. One of a base class's type is as many as that type
// has, as no value stands for a base class with fields.
template <class T, class Field>
constexpr std::size_t counted_as() {
  if constexpr (std::is_base_of_v<Field, T>) {
    return fields<Field, T>();
  } else {
    return 1;
  }
}
// What fields<T>() is when these are all of T's fields.
template <class T, class... Member>
constexpr std::size_t fields_listed(const std::tuple<Member...>& /*members*/) {
  return (std::size_t{0} + ... + counted_as<T, decltype(field_of(std::declval<Member>()))>());
}
// Whether one field is among these more than once.
template <class... Member>
constexpr bool repeats(const std::tuple<Member...>& members) {
  const auto same = []<class One, class Other>(One one, Other other) {
    if constexpr (std::same_as<One, Other>) {
      return one == other;
    } else {
      return false;
    }
  };
  return std::apply(
      [&](auto... each) {
        const auto times = [&](auto one) { return (0 + ... + int{same(one, each)}); };
        return ((times(each) > 1) || ...);
      },
      members);
}

template <class T>
inline constexpr bool kHoldsReal = std::floating_point<T>;
template <class T>
inline constexpr bool kHoldsReal<std::optional<T>> = kHoldsReal<T>;
template <class T>
inline constexpr bool kHoldsReal<std::vector<T>> = kHoldsReal<T>;

template <auto Member>
struct FieldTag {};
template <class T, auto Member>
concept HasDecimals = requires(const T* none) { poseidon_decimals(none, FieldTag<Member>{}); };
// What POSEIDON_DECIMALS says of the field at this place in T's POSEIDON_STRUCT line, or nothing.
template <class T, std::size_t Place>
constexpr std::optional<std::uint8_t> decimals_of() {
  constexpr const T* kNone = nullptr;
  constexpr auto kMember = std::get<Place>(poseidon_describe(kNone).members);
  if constexpr (HasDecimals<T, kMember>) {
    return poseidon_decimals(kNone, FieldTag<kMember>{});
  } else {
    return std::nullopt;
  }
}

template <DescribedType T>
  requires std::is_enum_v<T>
struct Convert<T> {
  static const std::vector<std::string>& names() {
    static const std::vector<std::string> kNames = split_names(poseidon_describe(none).listed);
    return kNames;
  }
  static Type type() {
    return Type::enumeration(std::string{poseidon_describe(none).name}, names());
  }
  static Value to(T plain) {
    const auto& values = poseidon_describe(none).members;
    const auto found = std::ranges::find(values, plain);
    if (found == values.end()) {
      throw std::out_of_range("holds a value that " + std::string{poseidon_describe(none).name} +
                              " does not list");
    }
    return names()[static_cast<std::size_t>(found - values.begin())];
  }
  static T from(const Value& value) {
    const auto found = std::ranges::find(names(), std::get<std::string>(value));
    if (found == names().end()) {
      throw std::out_of_range("holds a symbol that " + std::string{poseidon_describe(none).name} +
                              " does not list");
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
    using Members = decltype(poseidon_describe(none).members);
    static_assert(listed(poseidon_describe(none).listed) == std::tuple_size_v<Members>,
                  "POSEIDON_STRUCT needs its fields named, with no stray comma.");
    static_assert(!repeats(poseidon_describe(none).members),
                  "POSEIDON_STRUCT lists a field more than once.");
    static_assert(
        !std::is_aggregate_v<T> || fields<T>() == fields_listed<T>(poseidon_describe(none).members),
        "POSEIDON_STRUCT must list every field of the struct, its base classes' too. If it does, a "
        "base class has a constructor: give that class default member values instead.");
    static_assert(all_plain(poseidon_describe(none).members),
                  "A field of this struct has a type Poseidon cannot carry. " POSEIDON_NOT_PLAIN);
    static const std::vector<std::string> kNames = split_names(poseidon_describe(none).listed);
    return kNames;
  }
  // Described once, so a default that differs from one `T{}` to the next (a clock, a counter)
  // is still one type. A struct that holds itself, in a list or an optional, has no type: this
  // throws, each time it is asked.
  static Type type() {
    thread_local bool describing = false;
    if (describing) {
      throw std::logic_error(std::string{poseidon_describe(none).name} + " holds itself");
    }
    describing = true;
    try {
      static const Type kType = describe();
      describing = false;
      return kType;
    } catch (...) {
      describing = false;
      throw;
    }
  }
  // A field that cannot be carried, an enum value its line leaves out, is named.
  static Value to(const T& plain) {
    Record record;
    record.reserve(names().size());
    const auto carry = [&](const auto& field) {
      const std::string& name = names()[record.size()];
      try {
        record.push_back({.name = name, .value = field});
      } catch (const std::exception& error) {
        throw std::out_of_range(in_field(name, error.what()));
      }
    };
    std::apply([&](auto... member) { (carry(plain.*member), ...); },
               poseidon_describe(none).members);
    return record;
  }
  static T from(const Value& value) {
    const auto& record = std::get<Record>(value);
    if (record.size() != names().size()) {
      throw std::invalid_argument("does not hold a " + std::string{poseidon_describe(none).name});
    }
    T plain{};
    std::size_t next = 0;
    const auto read = [&](auto member) {
      const Field& field = record[next];
      if (field.name != names()[next++]) {
        throw std::invalid_argument("does not hold a " + std::string{poseidon_describe(none).name});
      }
      try {
        plain.*member = from_value<std::remove_cvref_t<decltype(plain.*member)>>(field.value);
      } catch (const std::exception& error) {
        throw std::invalid_argument(in_field(field.name, error.what()));
      }
    };
    std::apply([&](auto... member) { (read(member), ...); }, poseidon_describe(none).members);
    return plain;
  }

 private:
  static Type describe() {
    static_assert(std::default_initializable<T>,
                  "A struct with a Poseidon type is made from nothing, `T{}`: its fields are the "
                  "defaults. Give it a constructor that takes no arguments.");
    const std::string name{poseidon_describe(none).name};
    const T made{};  // its fields are the defaults. What its constructor throws is not ours to word
    Value carried;
    try {
      carried = to(made);
    } catch (const std::exception& error) {
      throw std::logic_error(name + ": the default of " + error.what() +
                             ". Give the field a default that its type can carry");
    }
    std::vector<FieldSpec> fields;
    const auto add = [&]<std::size_t Place>() {
      constexpr auto member = std::get<Place>(poseidon_describe(none).members);
      Field& field = std::get<Record>(carried)[Place];
      fields.push_back({.name = std::move(field.name),
                        .type = type_of<std::remove_cvref_t<decltype(made.*member)>>(),
                        .fallback = std::move(field.value),
                        .decimals = decimals_of<T, Place>()});
    };
    [&]<std::size_t... Place>(std::index_sequence<Place...>) {
      (add.template operator()<Place>(), ...);
    }(std::make_index_sequence<std::tuple_size_v<decltype(poseidon_describe(none).members)>>{});
    return Type::structure(name, std::move(fields));
  }
  static constexpr const T* none = nullptr;
};

}  // namespace detail
}  // namespace poseidon

// NOLINTBEGIN(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
// POSEIDON_EACH(prefix, a, b) is `prefix a, prefix b,` for up to 64 names.
#define POSEIDON_PARENS ()
#define POSEIDON_EXPAND(...) \
  POSEIDON_EXPAND1(POSEIDON_EXPAND1(POSEIDON_EXPAND1(POSEIDON_EXPAND1(__VA_ARGS__))))
#define POSEIDON_EXPAND1(...) \
  POSEIDON_EXPAND2(POSEIDON_EXPAND2(POSEIDON_EXPAND2(POSEIDON_EXPAND2(__VA_ARGS__))))
#define POSEIDON_EXPAND2(...) \
  POSEIDON_EXPAND3(POSEIDON_EXPAND3(POSEIDON_EXPAND3(POSEIDON_EXPAND3(__VA_ARGS__))))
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
//   POSEIDON_STRUCT(Waypoint, "example.Waypoint", at, radius)
#define POSEIDON_STRUCT(T, name, ...)                                                     \
  [[maybe_unused]] constexpr auto poseidon_describe(const T* /*none*/) {                  \
    return ::poseidon::detail::Described{name, #__VA_ARGS__,                              \
                                         ::std::tuple{POSEIDON_EACH(&T::, __VA_ARGS__)}}; \
  }
// How many decimals another robot gets of a field that holds a float, or an optional or a list of
// them, 0 to 15. Its own robot keeps the number as it is. With 6 a latitude is good to 0.1 m, and
// takes 4 bytes on a link in place of 8. A number that has more than 15 digits even so, or is not a
// number, is sent as it is.
// Every robot needs the same decimals for a field, or the others do not read its key, and the log
// says so. Write it after the struct's POSEIDON_STRUCT, in the struct's namespace, a line for each
// such field:
//   POSEIDON_DECIMALS(Waypoint, radius, 2)
#define POSEIDON_DECIMALS(T, field, count)                                                      \
  [[maybe_unused]] constexpr ::std::uint8_t poseidon_decimals(                                  \
      const T* /*none*/, ::poseidon::detail::FieldTag<&T::field> /*which*/) {                   \
    static_assert(::poseidon::detail::kHoldsReal<decltype(T::field)>,                           \
                  "POSEIDON_DECIMALS is for a float or double, or an optional or vector of "    \
                  "them.");                                                                     \
    static_assert((count) >= 0 && (count) <= ::poseidon::kMostDecimals,                         \
                  "POSEIDON_DECIMALS takes 0 to 15 decimals.");                                 \
    static_assert(::std::integral<decltype(count)>, "POSEIDON_DECIMALS takes a whole number."); \
    return count;                                                                               \
  }                                                                                             \
  static_assert(::poseidon::detail::HasDecimals<T, &T::field>,                                  \
                "POSEIDON_DECIMALS goes in the namespace of the type, not inside a class.");
// The same for an enum, then every value:
//   enum class Gait { Walk, Run };
//   POSEIDON_ENUM(Gait, "example.Gait", Walk, Run)
#define POSEIDON_ENUM(T, name, ...)                                                      \
  [[maybe_unused]] constexpr auto poseidon_describe(const T* /*none*/) {                 \
    return ::poseidon::detail::Described{name, #__VA_ARGS__,                             \
                                         ::std::array{POSEIDON_EACH(T::, __VA_ARGS__)}}; \
  }
// NOLINTEND(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
