#pragma once

#include <expected>
#include <string>

#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/value.hpp"

// A Forge type or value as its Triton message, and back. The Core and a client share this, so
// the wire means one thing: a value carries no field names and no symbols, and its type reads it.
namespace poseidon::triton {

void to_wire(const Type& type, v1::TypeRef& sent);
// A struct or an enum, for catalog/types.
void to_wire(const Type& type, v1::TypeDescriptor& sent);
// `value` is one coerce(value, type) gave: every field, in the type's order.
void to_wire(const Value& value, const Type& type, v1::Value& sent);

// The value as a file would hold it, for coerce(value, type) to fit: a struct's fields by name,
// without those the sender left to their defaults, and an enum's symbol. Or why it is no value
// of that type's shape.
std::expected<Value, std::string> from_wire(const v1::Value& sent, const Type& type);

}  // namespace poseidon::triton
