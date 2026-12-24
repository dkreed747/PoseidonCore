#include "poseidon/core/team/operators.hpp"

#include <algorithm>
#include <format>
#include <string>

#include "poseidon/core/team/wire.hpp"

namespace poseidon::team {

std::uint32_t check_of(const Operators& operators) {
  if (operators.empty()) {
    return 0;
  }
  std::string lines;
  for (const auto& [number, each] : operators) {
    lines += std::format("{} {} {}\n", number, each.name, each.role);
  }
  return std::max(name_hash(lines), 1U);
}

}  // namespace poseidon::team
