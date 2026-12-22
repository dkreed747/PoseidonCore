#include "sim/target.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "marine/platform.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/registry.hpp"

extern "C" void poseidon_register(poseidon::Registry& registry);

namespace {
using marine::Contact;
using marine::GeoPosition2D;
using marine::LocalPosition2D;
using sim::Target;
using sim::Track;

constexpr GeoPosition2D kCenter{.latitude = 60, .longitude = 5};
constexpr double kEverywhere = 1e6;  // a detector's range, metres

double metres(const GeoPosition2D& here, const GeoPosition2D& there) {
  const LocalPosition2D way = marine::to_local(here, there);
  return std::hypot(way.north, way.east);
}
poseidon::Time ago(std::chrono::seconds time) { return std::chrono::system_clock::now() - time; }

// The contact there must be.
Contact sighting(sim::Detector& detector, double now, const GeoPosition2D& here) {
  const auto contact = detector.look(now, here);
  EXPECT_TRUE(contact.has_value()) << now;
  return contact.value_or(Contact{});
}

TEST(Track, KeepsItsSpeedAndItsCourseBetweenTurnsAndStaysInItsArea) {
  Track track{{.center = kCenter, .radius = 50, .speed = 1.5}};
  Track::Point last = track.at(0);
  EXPECT_EQ(last.position, kCenter);
  int turns = 0;
  for (int second = 1; second <= 3600; ++second) {
    const Track::Point next = track.at(second);
    const LocalPosition2D way = marine::to_local(last.position, next.position);
    EXPECT_NEAR(std::hypot(way.north, way.east), 1.5, 1e-3) << second;
    EXPECT_NEAR(std::remainder(
                    (std::atan2(way.east, way.north) * 180 / std::numbers::pi) - last.course, 360),
                0, 1e-2)
        << second;
    EXPECT_LE(metres(kCenter, next.position), 50.001) << second;
    EXPECT_TRUE(next.course >= 0 && next.course < 360) << next.course;
    if (next.course != last.course) {
      EXPECT_EQ(second % 10, 0);
      ++turns;
    }
    last = next;
  }
  EXPECT_GT(turns, 300);
}

TEST(Track, IsTheSameHoweverOftenItIsAskedAndAnotherForAnotherSeed) {
  const Target target{.center = kCenter, .start = {.north = 20, .east = -30}, .seed = 7};
  Track often{target};
  Track once{target};
  for (int tick = 0; tick < 5000; ++tick) {
    often.at(tick * 0.1);
  }
  const GeoPosition2D end = once.at(500).position;
  EXPECT_EQ(often.at(500).position, end);
  // Pinned, as two Cores, perhaps of two builds, must agree.
  const LocalPosition2D from_center = marine::to_local(kCenter, end);
  EXPECT_NEAR(from_center.north, 70.191010, 1e-5);
  EXPECT_NEAR(from_center.east, -14.834788, 1e-5);

  Target other = target;
  other.seed = 8;
  EXPECT_GT(metres(Track{other}.at(500).position, end), 1);
}

TEST(Track, WaitsAtItsStartUntilItSetsOut) {
  Track track{{.center = kCenter}};
  EXPECT_EQ(track.at(-5).position, kCenter);
  EXPECT_EQ(track.at(-5).speed, 0);
  EXPECT_EQ(track.at(5).speed, 0.5);
  EXPECT_NEAR(metres(kCenter, track.at(5).position), 2.5, 1e-6);
}

TEST(Track, RefusesATargetThatCannotBe) {
  EXPECT_THROW(Track{Target{}}, std::invalid_argument);  // no center
  EXPECT_THROW(Track({.center = GeoPosition2D{.latitude = 90, .longitude = 0}}),
               std::invalid_argument);
  EXPECT_THROW(Track({.center = kCenter, .speed = -1}), std::invalid_argument);
  EXPECT_THROW(Track({.center = kCenter, .radius = 9, .speed = 1}), std::invalid_argument);
  EXPECT_THROW(Track({.center = kCenter, .start = {.north = 80, .east = 80}}),
               std::invalid_argument);
  EXPECT_THROW(Track({.center = kCenter, .starts = ago(std::chrono::days{400})}),
               std::invalid_argument);
  EXPECT_NO_THROW(Track({.center = kCenter, .starts = ago(std::chrono::days{300})}));
}

TEST(Detector, SeesTheTargetWithinItsRangeOnly) {
  sim::Detector detector{{.center = kCenter, .speed = 0}, 100};
  const Contact near = sighting(detector, 3, marine::to_geo(kCenter, {.north = 99, .east = 0}));
  EXPECT_EQ(near.id, 1);
  EXPECT_EQ(near.position, kCenter);
  EXPECT_FALSE(detector.look(4, marine::to_geo(kCenter, {.north = 0, .east = 101})).has_value());
  const Contact again = sighting(detector, 5, kCenter);
  EXPECT_EQ(again, near);
}

TEST(Detector, ReportsTheCourseAndTheSpeedOfTheTarget) {
  const Target target{.center = kCenter, .speed = 1.5, .seed = 3};
  sim::Detector detector{target, kEverywhere};
  Track track{target};
  for (int now = 0; now < 100; now += 5) {
    const Contact contact = sighting(detector, now, kCenter);
    const Track::Point there = track.at(now);
    EXPECT_EQ(contact.position, there.position);
    EXPECT_EQ(contact.course, there.course);
    EXPECT_EQ(contact.speed, 1.5);
  }
}

// Two Cores of one world: each has a clock of its own, that began when it did, and its own origin.
TEST(Detector, TwoCoresStartedApartSeeOneTargetWhenItsStartIsAWallTime) {
  const Target target{.center = kCenter, .speed = 2, .starts = ago(std::chrono::hours{1})};
  sim::Detector first{target, kEverywhere};
  sim::Detector second{target, kEverywhere};
  const auto before = std::chrono::steady_clock::now();
  const Contact one = sighting(first, 1000, kCenter);
  const Contact two = sighting(second, 0.1, marine::to_geo(kCenter, {.north = 500, .east = 0}));
  // They looked a moment apart, and it moved no more than that.
  const std::chrono::duration<double> apart = std::chrono::steady_clock::now() - before;
  EXPECT_LE(metres(one.position, two.position), (2 * apart.count()) + 1e-3);
  // An hour on its way, not at its start.
  EXPECT_LE(metres(one.position, Track{target}.at(3600).position), (2 * apart.count()) + 1);
}

// What a mission sees of the detector: a contact, or nothing.
struct Lookout : poseidon::Action {
  poseidon::In<std::optional<Contact>> contact{this, "contact", "",
                                               poseidon::Ref{"detector.contact"}};
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    seen.push_back(contact(ctx));
    return poseidon::Status::Running;
  }
  static inline std::vector<std::optional<Contact>> seen;  // a tick each
};
// Drives north at 2 m/s.
struct Cruise : poseidon::Action {
  poseidon::Out<double> speed{this, "speed", "", poseidon::Ref{"autopilot.speed"}};
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    speed.set(ctx, 2.0);
    return poseidon::Status::Running;
  }
};

TEST(Detector, AMissionSeesTheTargetInRangeAndDropsItAfterItLeaves) {
  // The scout starts 150 m south of the target, which lies still, and passes it.
  const auto platform = poseidon::io_settings_from_yaml(R"(
sim:
  geo_origin: { latitude: 59.99, longitude: 5 }
  start: { north: 964, east: 0 }
  target: { center: { latitude: 60, longitude: 5 }, speed: 0 }
  detector_range: 50
)");
  ASSERT_TRUE(platform.has_value()) << platform.error().front();
  poseidon::Registry registry;
  add_composites(registry);
  poseidon_register(registry);
  registry.add<Lookout>("Lookout", "");
  registry.add<Cruise>("Cruise", "");
  LocalPosition2D scout;
  std::vector<double> range;  // from the scout to the target, a tick each
  const GeoPosition2D origin{.latitude = 59.99, .longitude = 5};
  const auto sink = [&](double /*now*/, const std::vector<poseidon::Event>& events) {
    for (const poseidon::Event& event : events) {
      const auto* written = std::get_if<poseidon::KeyWritten>(&event);
      if (written != nullptr && written->key == "nav.position") {
        scout = from_value<LocalPosition2D>(*written->value);
      }
    }
    range.push_back(metres(marine::to_geo(origin, scout), kCenter));
  };
  poseidon::Engine engine{registry, sink, *platform};
  auto tree =
      poseidon::compile({.name = "scout",
                         .keys = {},
                         .root = {.type = "Parallel",
                                  .ports = {},
                                  .children = {{.type = "Cruise", .ports = {}, .children = {}},
                                               {.type = "Lookout", .ports = {}, .children = {}}}}},
                        registry);
  ASSERT_TRUE(tree.has_value()) << tree.error().front();
  Lookout::seen.clear();
  engine.start(*std::move(tree));
  for (int tick = 1; tick <= 1500; ++tick) {
    engine.tick(tick * 0.1);
  }

  ASSERT_EQ(Lookout::seen.size(), range.size());
  int in_range = 0;
  int last_in_range = 0;
  int kept = 0;  // ticks that still have the contact once it is out of range
  for (std::size_t tick = 0; tick < range.size(); ++tick) {
    const bool seen = Lookout::seen[tick].has_value();
    if (range[tick] < 50) {
      ++in_range;
      EXPECT_TRUE(seen) << tick;
    } else if (in_range == 0) {
      EXPECT_FALSE(seen) << tick;
    } else if (seen) {
      EXPECT_EQ(++kept, static_cast<int>(tick) - last_in_range) << "seen again";
    }
    last_in_range = range[tick] < 50 ? static_cast<int>(tick) : last_in_range;
  }
  EXPECT_NEAR(in_range, 500, 2);  // 100 m at 2 m/s, 10 ticks a second
  EXPECT_NEAR(kept, marine::kMaxAge * 10, 1);
}
}  // namespace
