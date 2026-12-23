#include "poseidon/core/engine/columns.hpp"

#include <cstddef>
#include <format>
#include <stdexcept>
#include <variant>

namespace poseidon {

// NOLINTNEXTLINE(misc-no-recursion)
std::string csv_columns_after_comma(const std::string& name, const Type& type) {
  if (type.kind == Type::Optional) {
    return csv_columns_after_comma(name, type.item.front());
  }
  if (type.kind == Type::Struct) {
    std::string columns;
    for (const FieldSpec& field : type.fields) {
      columns += csv_columns_after_comma(name + "." + field.name, field.type);
    }
    return columns;
  }
  if (type.kind == Type::Int || type.kind == Type::Float || type.kind == Type::Bool) {
    return "," + name;
  }
  throw std::runtime_error(
      std::format("'{}' is a {}, not a number, a bool, or a struct or an optional of them", name,
                  type_name(type)));
}

// NOLINTNEXTLINE(misc-no-recursion)
std::string csv_cells_after_comma(const Type& type, const Value* value) {
  if (type.kind == Type::Optional) {
    return csv_cells_after_comma(type.item.front(), value);
  }
  if (type.kind == Type::Struct) {
    const auto* fields = std::get_if<Record>(value);
    std::string cells;
    for (std::size_t place = 0; place < type.fields.size(); ++place) {
      cells += csv_cells_after_comma(type.fields[place].type,
                                     fields != nullptr ? &(*fields)[place].value : nullptr);
    }
    return cells;
  }
  if (value == nullptr || std::holds_alternative<std::monostate>(*value)) {
    return ",";
  }
  if (const bool* flag = std::get_if<bool>(value)) {
    return *flag ? ",1" : ",0";
  }
  return "," + to_text(*value);
}

}  // namespace poseidon
