#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "poseidon/core/team/frame.hpp"
#include "poseidon/value.hpp"

namespace poseidon::team {

Bytes pack(const Value& value, const Type& type);
std::optional<Value> unpack(std::span<const std::byte> bytes, const Type& type);

std::uint32_t name_hash(std::string_view name);
std::uint16_t short_type_hash(const Type& type);

}  // namespace poseidon::team
