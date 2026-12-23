#pragma once

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/value.hpp"

// A Forge type or value as its Triton message, and back. The Core and a client share this, so
// the wire means one thing: a value carries no field names and no symbols, and its type reads it.
namespace poseidon::triton {

bool is_utf8(std::string_view text);
std::string as_utf8(std::string text);

void to_wire(const Type& type, v1::TypeRef& sent);
// A struct or an enum, for catalog/types.
void to_wire(const Type& type, v1::TypeDescriptor& sent);
// `value` is one coerce(value, type) gave: every field, in the type's order.
void to_wire(const Value& value, const Type& type, v1::Value& sent);
[[nodiscard]] bool to_wire(const Value& value, const Type& type, v1::Value& sent,
                           std::size_t& room);

// The value as a file would hold it, for coerce(value, type) to fit: a struct's fields by name,
// without those the sender left to their defaults, and an enum's symbol. Or why it is no value
// of that type's shape.
std::expected<Value, std::string> from_wire(const v1::Value& sent, const Type& type);

// For a client. catalog/types as the table its values are read by: a type whose description
// names one the reply lacks is left out.
TypeTable from_wire(const google::protobuf::RepeatedPtrField<v1::TypeDescriptor>& sent);
// A port's or a field's type, or nothing if it names a struct or enum the table lacks.
std::optional<Type> from_wire(const v1::TypeRef& sent, const TypeTable& types);

}  // namespace poseidon::triton
