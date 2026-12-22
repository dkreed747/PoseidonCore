#include "sim/target.hpp"

#include <chrono>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace sim {
namespace {
using marine::LocalPosition2D;
using Seconds = std::chrono::duration<double>;

constexpr double kLeg = 10;   // seconds between two turns
constexpr double kTurn = 45;  // the most it turns, degrees
constexpr double kDegrees = 180 / std::numbers::pi;
// The oldest `starts`. The track is walked from there, leg by leg, inside one tick.
constexpr std::chrono::days kOldest{366};

poseidon::Time wall_clock() { return std::chrono::system_clock::now(); }

double from_center(const LocalPosition2D& place) { return std::hypot(place.north, place.east); }

Target checked(Target target) {
  const auto refuse = [](const char* why) {
    throw std::invalid_argument(std::string{"sim: setting 'target' "} + why);
  };
  if (!target.center || !marine::is_origin(*target.center)) {
    refuse("needs a 'center', on the Earth and off the poles");
  }
  if (target.speed < 0) {
    refuse("has a 'speed' below 0");
  }
  if (target.radius < target.speed * kLeg) {
    refuse("has a 'radius' of less than 10 s at its 'speed', too small to turn in");
  }
  if (from_center(target.start) > target.radius) {
    refuse("has a 'start' outside its 'radius'");
  }
  if (target.starts && *target.starts < wall_clock() - kOldest) {
    refuse("has a 'starts' more than a year ago");
  }
  return target;
}
}  // namespace

Track::Track(const Target& target)
    : target_{checked(target)},
      random_{static_cast<std::uint64_t>(target.seed)},
      from_{target.start},
      course_{draw() * 360} {
  turn();
}

Track::Point Track::at(double elapsed) {
  while (elapsed >= began_ + kLeg) {
    from_ = after(kLeg);
    began_ += kLeg;
    turn();
  }
  const auto center = target_.center.value_or(marine::GeoPosition2D{});  // it has one: checked
  const bool under_way = elapsed >= 0;  // before that it waits at its start
  return {.position = marine::to_geo(center, after(under_way ? elapsed - began_ : 0)),
          .course = course_,
          .speed = under_way ? target_.speed : 0};
}

LocalPosition2D Track::after(double seconds) const {
  const double way = target_.speed * seconds;
  return {.north = from_.north + (way * std::cos(course_ / kDegrees)),
          .east = from_.east + (way * std::sin(course_ / kDegrees))};
}

// Not a std::uniform_real_distribution: what that draws is up to the standard library.
double Track::draw() { return std::ldexp(static_cast<double>(random_()), -64); }

void Track::turn() {
  course_ += kTurn * ((2 * draw()) - 1);
  if (from_center(after(kLeg)) > target_.radius) {
    course_ = std::atan2(-from_.east, -from_.north) * kDegrees;
  }
  course_ -= 360 * std::floor(course_ / 360);
}

Detector::Detector(const Target& target, double range)
    : track_{target}, starts_{target.starts}, range_{range} {}

std::optional<marine::Contact> Detector::look(double now, const marine::GeoPosition2D& here) {
  const auto since_zero = std::chrono::duration_cast<poseidon::Duration>(Seconds{now});
  if (!zero_) {
    zero_ = wall_clock() - since_zero;
  }
  const poseidon::Time seen = *zero_ + since_zero;
  const Track::Point target = track_.at(starts_ ? Seconds{seen - *starts_}.count() : now);
  if (from_center(marine::to_local(here, target.position)) >= range_) {
    return std::nullopt;
  }
  return marine::Contact{.id = 1,
                         .position = target.position,
                         .course = target.course,
                         .speed = target.speed,
                         .seen = seen};
}

}  // namespace sim
