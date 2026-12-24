#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace poseidon::team {

struct Operator {
  std::string name;
  std::uint8_t role = 0;
};
using Operators = std::map<std::uint8_t, Operator>;

std::uint32_t check_of(const Operators& operators);

}  // namespace poseidon::team
