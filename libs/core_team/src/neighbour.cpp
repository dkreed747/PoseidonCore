#include "poseidon/core/team/neighbour.hpp"

#include <algorithm>
#include <cmath>

namespace poseidon::team {
namespace {
constexpr double kFirstCost = 0.2;
constexpr double kRatio = 1.8;
constexpr double kLastStep = 15;
constexpr double kShare = 0.1;

double log_held_up(const Capacity& can) {
  constexpr double kMost = 1e6;
  return std::log1p(std::min(std::max(0.0, can.air_s / (can.turn_s / 2)), kMost));
}

double exact_step(double turn_s, double log_held_up, double loss) {
  constexpr double kLeastArrive = 0.05;
  const double cost = (turn_s / 2) * std::exp(log_held_up) / std::max(1 - loss, kLeastArrive);
  return std::clamp(std::log(cost / kFirstCost) / std::log(kRatio), 0.0, kLastStep);
}
}  // namespace

double cost_of(std::uint8_t step) { return kFirstCost * std::pow(kRatio, step); }

bool Neighbour::hear(double now, const Capacity& can, std::uint8_t count) {
  if (now - second_began_ >= 1) {
    second_began_ = now;
    frames_in_second_ = 0;
  }
  constexpr double kAlwaysHeard = 20;
  constexpr double kFramesForATurn = 4;
  if (++frames_in_second_ > kAlwaysHeard + (kFramesForATurn / can.turn_s)) {
    return false;
  }
  last_ = now;
  const auto ahead = static_cast<std::int8_t>(count - count_.value_or(count - 1));
  constexpr int kMostLate = 16;
  if (ahead <= 0 && ahead >= -kMostLate) {
    missed_ &= ~(1ULL << static_cast<unsigned>(-ahead));
    return true;
  }
  constexpr int kMostMissed = 3;
  const auto missed = static_cast<unsigned>(std::clamp(ahead - 1, 0, kMostMissed));
  missed_ = (missed_ << (missed + 1)) | (((1ULL << missed) - 1) << 1U);
  log_held_up_ = std::lerp(log_held_up_, log_held_up(can), count_ ? kShare : 1);
  constexpr double kClearlyOff = 0.75;
  const double step = exact_step(can.turn_s, log_held_up_, loss());
  if (!count_ || std::abs(step - step_) > kClearlyOff) {
    step_ = static_cast<std::uint8_t>(std::lround(step));
  }
  count_ = count;
  return true;
}

bool Neighbour::is_lost(double now, const Capacity& can) const {
  constexpr double kTurns = 3;
  constexpr double kSlack = 0.5;
  constexpr double kLeast = 3;
  return now - last_ > std::max((kTurns * can.turn_s) + kSlack, kLeast);
}

double Neighbour::loss() const {
  double loss = 0;
  double share = kShare;
  for (std::uint64_t missed = missed_; missed != 0; missed >>= 1U) {
    loss += (missed & 1U) != 0 ? share : 0;
    share *= 1 - kShare;
  }
  return loss;
}

}  // namespace poseidon::team
