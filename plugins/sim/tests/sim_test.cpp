#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/registry.hpp"

extern "C" void poseidon_register(poseidon::Registry& registry);

namespace {
using poseidon::Settings;
using poseidon::Value;
using poseidon::Vec;

// The engine as the simulator sees it: where telemetry lands and what the tree commands.
struct World : poseidon::Ingest, poseidon::Commands {
  std::map<std::string, Value, std::less<>> seen;
  std::map<std::string, Value, std::less<>> commanded;
  int ticks = 0;

  void push(std::string_view key, Value value) override {
    seen.insert_or_assign(std::string{key}, std::move(value));
  }
  [[nodiscard]] const Value* get(std::string_view key) const override {
    const auto found = commanded.find(key);
    return found == commanded.end() ? nullptr : &found->second;
  }
  [[nodiscard]] double now() const override { return ticks * 0.1; }

  template <class T>
  [[nodiscard]] T at(std::string_view key) const {
    return std::get<T>(seen.find(key)->second);
  }
  [[nodiscard]] Vec position() const { return at<Vec>("nav.position"); }
};

struct SimTest : testing::Test {
  SimTest() { poseidon_register(registry); }

  // Makes the vehicle and gives it its first tick, which only sets its clock.
  void make(const Settings& settings = {}) {
    sim = registry.ios().front().make(world, settings);
    sim->send(world);
  }
  // Ticks at 10 Hz.
  void run(double seconds) {
    for (const int end = world.ticks + static_cast<int>(std::lround(seconds * 10));
         world.ticks < end;) {
      ++world.ticks;
      sim->send(world);
    }
  }

  poseidon::Registry registry;
  World world;
  std::unique_ptr<poseidon::Io> sim;
};

TEST_F(SimTest, ReportsEveryProfileKeyFromTheStart) {
  const poseidon::IoManifest& manifest = registry.ios().front();
  sim = manifest.make(world, {{"start", Vec{5, 6, 7}}, {"heading", 45}});
  ASSERT_EQ(world.seen.size(), manifest.telemetry.size());
  for (const poseidon::Key& key : manifest.telemetry) {
    ASSERT_TRUE(world.seen.contains(key.name)) << key.name;
    EXPECT_EQ(poseidon::type_of(world.seen.at(key.name)), key.type) << key.name;
  }
  EXPECT_EQ(world.position(), (Vec{5, 6, 7}));
  EXPECT_EQ(world.at<double>("nav.heading"), 45);  // an int setting is taken as a float
  EXPECT_FALSE(world.at<bool>("comms.connected"));
}

TEST_F(SimTest, DrivesAlongTheCommandedHeadingAtTheCommandedSpeed) {
  make({{"heading", 90.0}});
  world.commanded = {{"autopilot.heading", 90.0}, {"autopilot.speed", 1.0}};
  run(60);
  // 2 s to reach 1 m/s at 0.5 m/s^2 costs about a metre.
  EXPECT_NEAR(world.position()[1], 59, 0.1);
  EXPECT_NEAR(world.position()[0], 0, 1e-9);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 1);

  world.commanded["autopilot.speed"] = 9.0;  // more than it has
  run(10);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 2);
}

TEST_F(SimTest, TurnsTheShortWayAtALimitedRate) {
  make({{"heading", 350.0}});
  world.commanded = {{"autopilot.heading", 20.0}};
  run(1);
  EXPECT_NEAR(std::remainder(world.at<double>("nav.heading"), 360), 0,
              1e-9);  // 10 deg/s, via north
  run(5);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.heading"), 20);
}

TEST_F(SimTest, DivesAndLosesItsRadioThenSurfacesWhenTheSetpointIsGone) {
  make();
  world.commanded = {{"autopilot.depth", 10.0}, {"payload.enable", true}};
  run(30);
  EXPECT_DOUBLE_EQ(world.position()[2], 10);
  EXPECT_FALSE(world.at<bool>("comms.connected"));
  EXPECT_TRUE(world.at<bool>("payload.active"));

  world.commanded = {{"autopilot.depth", 0.0}};  // what the failsafe reads as
  run(30);
  EXPECT_DOUBLE_EQ(world.position()[2], 0);
  EXPECT_TRUE(world.at<bool>("comms.connected"));
  EXPECT_FALSE(world.at<bool>("payload.active"));
}

TEST_F(SimTest, DriftsWithTheCurrentWhenNothingIsCommanded) {
  make({{"current", Vec{0, 0.5}}});
  run(10);
  EXPECT_NEAR(world.position()[1], 5, 1e-9);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 0.5);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.heading"), 0);  // no heading setpoint: it holds
}

TEST_F(SimTest, GoingSlowlySavesBatteryAndAFlatBatteryStopsTheVehicle) {
  make({{"battery_wh", 1.0}});
  world.commanded = {{"autopilot.speed", 0.5}};
  run(10);
  const double slow = 1 - world.at<double>("engineering.battery");
  world.commanded = {{"autopilot.speed", 1.0}, {"autopilot.depth", 3.0}};
  run(10);
  const double fast = 1 - world.at<double>("engineering.battery") - slow;
  EXPECT_GT(fast, 2 * slow);
  EXPECT_TRUE(world.at<bool>("autopilot.engaged"));

  run(40);  // 120 W empties 1 Wh in 30 s
  EXPECT_EQ(world.at<double>("engineering.battery"), 0);
  EXPECT_FALSE(world.at<bool>("autopilot.engaged"));
  const Vec stopped = world.position();
  EXPECT_EQ(stopped[2], 0);  // on the surface, though 3 m is still commanded
  run(10);
  EXPECT_EQ(world.position(), stopped);
}

TEST_F(SimTest, TheSameTicksGiveTheSameTrack) {
  const auto mission = [this] {
    world = {};
    make({{"current", Vec{0.1, -0.2}}});
    world.commanded = {{"autopilot.heading", 135.0}, {"autopilot.speed", 1.5}};
    run(30);
    world.commanded = {{"autopilot.heading", 300.0}, {"autopilot.depth", 4.0}};
    run(30);
    return world.seen;
  };
  const auto first = mission();
  EXPECT_NE(std::get<Vec>(first.at("nav.position")), (Vec{0, 0, 0}));
  EXPECT_EQ(mission(), first);
}

TEST_F(SimTest, RefusesASettingItDoesNotKnowOrOfTheWrongShape) {
  EXPECT_THROW(make({{"curent", Vec{0, 0.5}}}), std::invalid_argument);
  EXPECT_THROW(make({{"current", 0.5}}), std::invalid_argument);
  EXPECT_THROW(make({{"current", Vec{0.5}}}), std::invalid_argument);
}
}  // namespace
