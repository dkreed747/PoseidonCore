#pragma once

#include <expected>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "poseidon/core/engine/engine.hpp"

namespace poseidon {

std::string to_yaml(const Progress& progress);
std::expected<Progress, std::string> progress_from_yaml(const std::string& text);

class LatestProgress {
 public:
  static constexpr double kPeriodSeconds = 1;

  const std::shared_ptr<const Progress>& after(Engine& engine, const std::vector<Event>& happened,
                                               double now);

 private:
  std::shared_ptr<const Progress> latest_;
  double looked_ = -std::numeric_limits<double>::infinity();
  double changed_ = -std::numeric_limits<double>::infinity();
};

}  // namespace poseidon
