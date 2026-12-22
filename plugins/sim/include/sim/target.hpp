#pragma once

#include <cstdint>
#include <optional>
#include <random>

#include "marine/platform.hpp"

// What is in the simulated ocean besides the vehicle: a target that no Core drives, and the
// vehicle's detector that sees it.
namespace sim {

// The simulator's `target` setting. The target keeps its speed and wanders about an area. Cores
// that are given the same one see the same target, whatever origin each has.
struct Target {
  std::optional<marine::GeoPosition2D> center = std::nullopt;  // of its area. Required
  double radius = 100;                                         // of its area, metres
  marine::LocalPosition2D start{};                             // metres from the center
  double speed = 0.5;                                          // m/s
  std::int64_t seed = 1;                                       // another seed is another track
  // When it sets out, by the wall clock: what two Cores need, as each starts at a time of its own.
  // Without it the target sets out when the Core does, and a flight can be repeated.
  std::optional<poseidon::Time> starts = std::nullopt;
};
POSEIDON_STRUCT(Target, "sim.Target", center, radius, start, speed, seed, starts)

// The target's track. It turns every 10 s, by up to 45 degrees at random, or to the center where
// it would leave its area. Its place depends on the time only, never on when it was asked before.
class Track {
 public:
  explicit Track(const Target& target);  // throws std::invalid_argument for one that cannot be

  struct Point {
    marine::GeoPosition2D position;
    double course = 0;  // degrees true
    double speed = 0;   // m/s
  };
  // Where it is `elapsed` seconds after it set out. Not earlier than the last time asked for.
  Point at(double elapsed);

 private:
  [[nodiscard]] marine::LocalPosition2D after(double seconds) const;  // on the present leg
  [[nodiscard]] double draw();                                        // from 0 to 1
  void turn();

  Target target_;
  std::mt19937_64 random_;
  marine::LocalPosition2D from_;  // where the present leg began, metres from the center
  double began_ = 0;              // and when
  double course_ = 0;             // degrees true
};

// Sees the target nearer than `range` metres, over the ground, and reports it as it is, without
// noise.
class Detector {
 public:
  Detector(const Target& target, double range);

  // What it sees from `here` at `now`, a tick's time. For a target with a `starts` the first look
  // reads the wall clock, once.
  std::optional<marine::Contact> look(double now, const marine::GeoPosition2D& here);

 private:
  Track track_;
  std::optional<poseidon::Time> starts_;
  double range_;
  std::optional<double> set_out_;  // when the target did, on the ticks' clock
};

}  // namespace sim
