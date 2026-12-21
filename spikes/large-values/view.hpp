// Two candidates of issue #89, only as far as measuring them needs.
#pragma once

#include <tuple>

#include "poseidon/value.hpp"

namespace poseidon {

// Reads a stored value in place. The blackboard holds a value in its type's own form, so a field
// is found by its place with no name to compare. Valid for the tick.
template <class T>
class View {
 public:
  explicit View(const Value& value) : value_{&value} {}

  // A struct's field: a scalar as itself, anything larger as its own View.
  template <auto member>
  [[nodiscard]] decltype(auto) get() const {
    return View<std::remove_cvref_t<decltype(std::declval<T>().*member)>>::read(
        std::get_if<Record>(value_)->operator[](place<member>()).value);
  }
  [[nodiscard]] std::size_t size() const { return std::get_if<List>(value_)->size(); }
  [[nodiscard]] decltype(auto) operator[](std::size_t item) const {
    return View<typename T::value_type>::read((*std::get_if<List>(value_))[item]);
  }
  static decltype(auto) read(const Value& value) {
    if constexpr (detail::Shape<T>) {
      return *std::get_if<T>(&value);
    } else {
      return View{value};
    }
  }

 private:
  template <auto member>
  static consteval std::size_t place() {
    constexpr auto kMembers = poseidon_describe(static_cast<const T*>(nullptr)).members;
    return std::apply(
        [](auto... each) {
          std::size_t at = 0;
          bool found = false;
          const auto look = [&](auto one) {
            if constexpr (std::is_same_v<decltype(one), decltype(member)>) {
              found = found || one == member;
            }
            at += found ? 0 : 1;
          };
          (look(each), ...);
          return at;
        },
        kMembers);
  }
  const Value* value_;
};

// Whether a value already is in the type's own form, so that it can be moved in and not rebuilt.
// Every value a plugin makes from a T is. One from a file or a client may not be: coerce it.
inline bool settled(const Value& value, const Type& type) {
  switch (type.kind) {
    case Type::Optional:
      return value.index() == 0 || settled(value, type.args.front());
    case Type::List: {
      const auto* list = std::get_if<List>(&value);
      return list != nullptr && std::ranges::all_of(*list, [&type](const Value& item) {
               return settled(item, type.args.front());
             });
    }
    case Type::Struct: {
      const auto* record = std::get_if<Record>(&value);
      if (record == nullptr || record->size() != type.names.size()) {
        return false;
      }
      for (std::size_t at = 0; at < record->size(); ++at) {
        if ((*record)[at].name != type.names[at] || !settled((*record)[at].value, type.args[at])) {
          return false;
        }
      }
      return true;
    }
    case Type::Enum: {
      const auto* text = std::get_if<std::string>(&value);
      return text != nullptr && std::ranges::contains(type.names, *text);
    }
    default:
      return value.index() == std::to_underlying(type.kind) + 1U;
  }
}

}  // namespace poseidon
