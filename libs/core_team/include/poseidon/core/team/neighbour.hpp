#pragma once

#include <cstdint>
#include <limits>
#include <optional>

#include "poseidon/link.hpp"

namespace poseidon::team {

double cost_of(std::uint8_t step);

class Neighbour {
 public:
  bool hear(double now, const Capacity& can, std::uint8_t count);
  [[nodiscard]] bool is_lost(double now, const Capacity& can,
                             double silent_until = -std::numeric_limits<double>::infinity()) const;
  [[nodiscard]] double loss() const;
  [[nodiscard]] std::uint8_t step() const { return step_; }

 private:
  double last_ = 0;
  std::optional<std::uint8_t> count_;
  std::uint64_t missed_ = 0;
  double log_air_ = 0;
  std::uint8_t step_ = 0;
  double second_began_ = 0;
  int frames_in_second_ = 0;
};

}  // namespace poseidon::team
