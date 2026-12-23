#pragma once

#include <string>

#include "poseidon/value.hpp"

namespace poseidon {

std::string csv_columns_after_comma(const std::string& name, const Type& type);
std::string csv_cells_after_comma(const Type& type, const Value* value);

}  // namespace poseidon
