#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "uuv/platform.hpp"

namespace {
using namespace poseidon;
using marine::LocalPosition2D;
using Floats = std::vector<double>;

// The behaviors and the simulator, loaded as the Core loads them, under the real engine.
struct Behaviors : testing::Test {
  explicit Behaviors(const std::vector<const char*>& directories = {SIM_DIR, PLUGIN_DIR}) {
    for (const char* directory : directories) {
      EXPECT_EQ(load_plugins(directory, registry), std::vector<std::string>{});
    }
    add_composites(registry);
  }

  // Starts a one-node mission in an ocean with the given settings.
  void start(std::string type, std::map<std::string, Binding, std::less<>> ports,
             const Settings& ocean = {}) {
    start(NodeDef{.type = std::move(type), .ports = std::move(ports), .children = {}}, ocean);
  }
  void start(NodeDef root, const Settings& ocean = {}) {
    engine = std::make_unique<Engine>(
        registry,
        [this](double /*now*/, const std::vector<Event>& events) {
          for (const Event& event : events) {
            if (const auto* written = std::get_if<KeyWritten>(&event)) {
              seen.insert_or_assign(written->key, *written->value);
            } else if (const auto* fault = std::get_if<Fault>(&event)) {
              faults.push_back(fault->what);
            }
          }
        },
        std::map<std::string, Settings, std::less<>>{{"sim", ocean}});
    auto tree = compile({.name = "test", .keys = {}, .root = std::move(root)}, registry);
    ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    engine->start(*std::move(tree));
  }
  // Ticks at 10 Hz for `seconds`, or until the mission ends. `each` sees every tick.
  template <class Each = void (*)()>
  std::optional<Status> run(double seconds, Each each = [] {}) {
    std::optional<Status> status = Status::Running;
    for (const int end = ticks + static_cast<int>(std::lround(seconds * 10));
         ticks < end && status == Status::Running;) {
      status = engine->tick(++ticks * 0.1);
      each();
    }
    return status;
  }
  template <class T>
  [[nodiscard]] T at(const std::string& key) const {
    return from_value<T>(seen.at(key));
  }
  // Metres over the ground from the vehicle to a point.
  [[nodiscard]] double range(const LocalPosition2D& point) const {
    const auto here = at<LocalPosition2D>("nav.position");
    return std::hypot(point.north - here.north, point.east - here.east);
  }

  Registry registry;
  std::map<std::string, Value, std::less<>> seen;  // the latest value written to each key
  std::vector<std::string> faults;
  std::unique_ptr<Engine> engine;
  int ticks = 0;
};

constexpr double kDegree = std::numbers::pi / 180;  // in radians
constexpr double kTurn = 2 * std::numbers::pi;

// A torpedo: below 0.7 m/s it neither turns nor dives, and its tightest circle is 8 m.
Settings torpedo(double current) {
  return {{"min_speed", 0.7}, {"yaw_rate", 0.0873}, {"current", Floats{0, current}}};
}

TEST_F(Behaviors, MoveToWaypointArrivesAcrossACurrentAndAtDepth) {
  const LocalPosition2D target{.north = 50, .east = 30};
  start("LocalMoveToWaypoint",
        {{"target", target}, {"depth", 5.0}, {"speed", 2}},  // an int literal is a float
        {{"current", Floats{0, 0.3}}});
  EXPECT_EQ(run(1), Status::Running);
  // Up-current of the bearing of 31 degrees, by asin(0.3 cos(31) / 2).
  EXPECT_NEAR(at<double>("autopilot.yaw"), (31 - 7.4) * kDegree, 0.2 * kDegree);
  EXPECT_EQ(at<double>("autopilot.speed"), 2);
  EXPECT_EQ(at<double>("autopilot.depth"), 5);

  EXPECT_EQ(run(120), Status::Success);
  EXPECT_LT(ticks, 400);  // 58 m at 2 m/s, plus the turn
  EXPECT_LE(range(target), 2);
  EXPECT_NEAR(at<double>("nav.depth"), 5, 2);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, MoveToWaypointWaitsOverTheTargetForTheDive) {
  const LocalPosition2D target{.north = 3, .east = 0};
  start("LocalMoveToWaypoint", {{"target", target}, {"depth", 10.0}, {"radius", 1.0}});
  EXPECT_EQ(run(15), Status::Running);  // there in a few seconds, but 10 m takes 20 s to dive
  EXPECT_LE(range(target), 1);
  EXPECT_EQ(at<double>("autopilot.speed"), 0);
  EXPECT_EQ(run(15), Status::Success);
  EXPECT_NEAR(at<double>("nav.depth"), 10, 1);
}

TEST_F(Behaviors, MoveToWaypointReachesATargetInsideItsTurningCircle) {
  // At 10 degrees/s the vehicle turns in 5.7 m per m/s, so full speed would circle these forever.
  for (const double speed : {1.0, 2.0}) {
    for (const double east : {3.0, 5.0, 8.0, 12.0}) {
      for (const double north : {0.0, -4.0}) {  // abeam and behind
        const LocalPosition2D target{.north = north, .east = east};
        start("LocalMoveToWaypoint",
              {{"target", target}, {"depth", 0.0}, {"speed", speed}, {"radius", 1.0}});
        EXPECT_EQ(run(40), Status::Success) << speed << " m/s to " << north << ", " << east;
        EXPECT_LE(range(target), 1);
      }
    }
  }
}

TEST_F(Behaviors, MoveToWaypointSucceedsAtOnceWhenAlreadyThere) {
  start("LocalMoveToWaypoint", {{"target", LocalPosition2D{.north = 7, .east = 7}}, {"depth", 3.0}},
        {{"start", LocalPosition2D{.north = 8, .east = 7}}, {"depth", 2.0}});
  EXPECT_EQ(run(1), Status::Success);
  EXPECT_EQ(ticks, 1);
  EXPECT_FALSE(seen.contains("autopilot.speed"));
}

TEST_F(Behaviors, DriftHoldsAnAreaSmallerThanItsTurningCircle) {
  const LocalPosition2D center{.north = 0, .east = 0};
  start("LocalDrift", {{"center", center}, {"depth", 0.0}, {"radius", 3.0}, {"speed", 2}},
        {{"current", Floats{0, 0.5}}});
  double farthest = 0;
  EXPECT_EQ(run(600, [&] { farthest = std::max(farthest, range(center)); }), Status::Running);
  EXPECT_LT(farthest, 4);  // the edge, plus the turn to face the center the first time
}

TEST_F(Behaviors, DriftSpendsNothingInsideTheAreaAndDrivesBackWhenCarriedOut) {
  const LocalPosition2D center{.north = 0, .east = 0};
  start("LocalDrift", {{"center", center}, {"depth", 0.0}, {"radius", 20.0}},
        {{"current", Floats{0, 0.5}}});
  run(39);  // 0.5 m/s takes 40 s to carry it 20 m
  EXPECT_EQ(at<double>("autopilot.speed"), 0);
  EXPECT_NEAR(range(center), 19.5, 0.1);

  double farthest = 0;
  double nearest = std::numeric_limits<double>::infinity();
  int returns = 0;
  bool returning = false;
  EXPECT_EQ(run(600,
                [&] {
                  farthest = std::max(farthest, range(center));
                  const bool driving = at<double>("autopilot.speed") > 0;
                  if (driving) {
                    EXPECT_NEAR(at<double>("autopilot.yaw"), 0.75 * kTurn,
                                1e-9);  // against the current
                    nearest = std::min(nearest, range(center));
                  }
                  returns += static_cast<int>(driving && !returning);
                  returning = driving;
                }),
            Status::Running);
  EXPECT_LT(farthest, 21);  // it overshoots the edge while it gets under way
  EXPECT_LT(nearest, 1);    // it aims up-current of the center, not at it
  EXPECT_GE(returns, 6);    // about 40 s out, 40 s back
  EXPECT_LE(returns, 8);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, LoiterHoldsACircleInACurrentForLessPowerThanCruising) {
  const LocalPosition2D center{.north = 0, .east = 20};
  start("LocalLoiter", {{"center", center}, {"depth", 5.0}}, {{"current", Floats{0.1, 0}}});
  run(120);  // reach the circle and settle on it
  const auto charge = at<double>("engineering.battery");
  double nearest = std::numeric_limits<double>::infinity();
  double farthest = 0;
  double turned = 0;
  auto yaw = at<double>("nav.yaw");
  EXPECT_EQ(run(300,
                [&] {
                  nearest = std::min(nearest, range(center));
                  farthest = std::max(farthest, range(center));
                  turned += std::remainder(at<double>("nav.yaw") - yaw, kTurn);
                  yaw = at<double>("nav.yaw");
                }),
            Status::Running);
  EXPECT_GT(nearest, 9.8);  // the circle is where it was asked for, not down-current
  EXPECT_LT(farthest, 10.2);
  EXPECT_GT(turned, 2 * kTurn);  // clockwise, a lap takes about two minutes
  EXPECT_EQ(at<double>("nav.depth"), 5);
  // Five minutes at the simulator's 1 m/s cost 120 W. At 0.5 m/s it is 32.5 W.
  EXPECT_LT(charge - at<double>("engineering.battery"), 0.3 * 120 * 300 / 3600 / 500);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, ABadLiteralNeverCompilesAndABadKeyValueFailsTheBehaviorBeforeASetpoint) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  using Ports = std::map<std::string, Binding, std::less<>>;
  const std::vector<std::tuple<std::string, Ports, std::string>> bad{
      {"LocalMoveToWaypoint",
       {{"target", LocalPosition2D{.north = 1, .east = nan}}, {"depth", 0.0}},
       "a point whose 'east' is a real number"},
      {"LocalDrift",
       {{"center", LocalPosition2D{.north = nan, .east = 1}}, {"depth", 0.0}, {"radius", 5.0}},
       "a point whose 'north' is a real number"},
      {"LocalLoiter",
       {{"center", LocalPosition2D{}},
        {"depth", 0.0},
        {"current", marine::Velocity2D{.north = nan, .east = 0}}},
       "a current whose 'north' is a real number"},
      {"LocalLoiter",
       {{"center", LocalPosition2D{}},
        {"depth", 0.0},
        {"current", marine::Velocity2D{.north = 0, .east = nan}}},
       "a current whose 'east' is a real number"},
      {"LocalMoveToWaypoint",
       {{"target", LocalPosition2D{.north = 9, .east = 9}}, {"depth", -1.0}},
       "at or below the surface"},
      {"LocalMoveToWaypoint",
       {{"target", LocalPosition2D{.north = 9, .east = 9}}, {"depth", 0.0}, {"speed", 0.0}},
       "a number above zero"},
      {"LocalDrift",
       {{"center", LocalPosition2D{.north = 9, .east = 9}}, {"depth", 0.0}, {"radius", -5.0}},
       "a number above zero"},
      {"LocalLoiter",
       {{"center", LocalPosition2D{.north = 9, .east = 9}}, {"depth", 0.0}, {"radius", 0.0}},
       "a number above zero"},
      {"LocalLoiter",
       {{"center", LocalPosition2D{.north = 9, .east = 9}}, {"depth", 0.0}, {"speed", nan}},
       "a number above zero"},
      {"PlatformReady", {{"reserve", 2.0}}, "from 0 to 1"},
  };
  for (const auto& [type, ports, why] : bad) {
    const auto tree =
        compile({.name = "bad", .keys = {}, .root = {.type = type, .ports = ports, .children = {}}},
                registry);
    ASSERT_FALSE(tree.has_value()) << type;
    EXPECT_TRUE(tree.error().front().contains("must be " + why)) << tree.error().front();
  }
  // The same checks meet a key's value when the behavior reads it: here the speed of a vehicle
  // at rest, zero, bound as the speed to drive at.
  start("LocalMoveToWaypoint", {{"target", LocalPosition2D{.north = 9, .east = 9}},
                                {"depth", 0.0},
                                {"speed", Ref{"nav.speed"}}});
  EXPECT_EQ(run(1), Status::Failure);
  EXPECT_EQ(faults, std::vector<std::string>{"input port 'speed' must be a number above zero"});
  EXPECT_FALSE(seen.contains("autopilot.yaw") || seen.contains("autopilot.speed") ||
               seen.contains("autopilot.depth"));
}

// A plugin of before the radians reads and writes degrees. The old names are gone, so its mission
// is refused, and no number is taken for the other unit.
TEST_F(Behaviors, ANodeThatUsesTheKeysInDegreesNeverCompiles) {
  struct OldPilot : Action {
    In<double> heading{this, "heading", "Degrees true", Ref{"nav.heading"}};
    Out<double> heading_setpoint{this, "heading_setpoint", "", Ref{"autopilot.heading"}};
    Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  };
  registry.add<OldPilot>("OldPilot", "");
  const auto tree = compile(
      {.name = "old", .keys = {}, .root = {.type = "OldPilot", .ports = {}, .children = {}}},
      registry);
  ASSERT_FALSE(tree.has_value());
  EXPECT_EQ(tree.error(),
            (std::vector<std::string>{
                "node 1 (OldPilot): port 'heading' needs key 'nav.heading', which nothing declares",
                "node 1 (OldPilot): port 'heading_setpoint' needs key 'autopilot.heading', which "
                "nothing declares"}));
}

// Left out, a depth of 0 would bring a submerged vehicle to the surface without a word.
TEST_F(Behaviors, APlaceWithoutADepthNeverCompiles) {
  const std::map<std::string, std::string> places{
      {"LocalMoveToWaypoint", "target"}, {"LocalDrift", "center"}, {"LocalLoiter", "center"}};
  for (const auto& [type, place] : places) {
    const NodeDef node{
        .type = type, .ports = {{place, LocalPosition2D{}}, {"radius", 5.0}}, .children = {}};
    const auto tree = compile({.name = "flat", .keys = {}, .root = node}, registry);
    ASSERT_FALSE(tree.has_value()) << type;
    EXPECT_EQ(tree.error(),
              std::vector<std::string>{"node 1 (" + type + "): port 'depth' is required"});
  }
}

TEST_F(Behaviors, MoveToWaypointMakesGoodAStraightLineAcrossTheCurrentItIsTold) {
  const LocalPosition2D target{.north = 100, .east = 0};
  const Settings ocean{{"current", Floats{0, 0.5}}};
  const auto widest = [&](std::map<std::string, Binding, std::less<>> ports) {
    ports.insert({{"target", target}, {"depth", 0.0}});
    double off = 0;
    start("LocalMoveToWaypoint", std::move(ports), ocean);
    EXPECT_EQ(run(200, [&] { off = std::max(off, at<LocalPosition2D>("nav.position").east); }),
              Status::Success);
    return off;
  };
  EXPECT_LT(widest({}), 2);                       // set off while it gathers way
  EXPECT_GT(widest({{"current", Value{}}}), 10);  // a platform that cannot tell the current
}

TEST_F(Behaviors, MoveToWaypointSaysOnceThatTheCurrentHoldsItAndDrivesOn) {
  start("LocalMoveToWaypoint",
        {{"target", LocalPosition2D{.north = 50, .east = 0}}, {"depth", 0.0}},
        {{"current", Floats{-1.2, 0}}});
  EXPECT_EQ(run(30), Status::Running);
  EXPECT_EQ(at<double>("autopilot.speed"), 1);
  EXPECT_EQ(faults, std::vector<std::string>{
                        "the current is too strong to reach the target at this speed"});
}

// Asked for 5 m/s, it corrects for the current with the 2 m/s that the vehicle has.
TEST_F(Behaviors, ASpeedAboveTheVehiclesTopIsToldOnceAndIsNoHelpAgainstACurrent) {
  const std::string too_fast = "a speed of 5 m/s is too fast: this vehicle goes 2 m/s at most";
  const LocalPosition2D there{.north = 50, .east = 0};
  const std::map<std::string, std::string> said{
      {"LocalMoveToWaypoint", "the current is too strong to reach the target at this speed"},
      {"LocalDrift", "the current is too strong to come back to the area at this speed"},
      {"LocalLoiter", "the current is too strong to hold the circle at this speed"}};
  for (const auto& [type, what] : said) {
    faults.clear();
    std::map<std::string, Binding, std::less<>> ports{{"depth", 0.0}, {"speed", 5.0}};
    ports.emplace(type == "LocalMoveToWaypoint" ? "target" : "center", there);
    ports.emplace("radius", 20.0);
    start(type, std::move(ports), {{"current", Floats{0, 2.5}}});
    EXPECT_EQ(run(20, [&] { EXPECT_LE(at<double>("autopilot.speed"), 2); }), Status::Running);
    EXPECT_EQ(faults, (std::vector<std::string>{too_fast, what})) << type;
  }
  faults.clear();
  start("LocalMoveToWaypoint", {{"target", there}, {"depth", 0.0}, {"speed", 5.0}},
        {{"current", Floats{0, 1}}});
  EXPECT_EQ(run(0.1), Status::Running);
  EXPECT_NEAR(at<double>("autopilot.yaw"), kTurn - std::asin(0.5), 1e-9);
  EXPECT_EQ(run(60), Status::Success);
  EXPECT_EQ(faults, std::vector<std::string>{too_fast});
}

TEST_F(Behaviors, ADepthBelowTheVehiclesDeepestFailsBeforeASetpoint) {
  const std::map<std::string, std::string> places{
      {"LocalMoveToWaypoint", "target"}, {"LocalDrift", "center"}, {"LocalLoiter", "center"}};
  for (const auto& [type, place] : places) {
    const auto dive = [&](double depth) {
      seen.clear();
      faults.clear();
      start(type, {{place, LocalPosition2D{}}, {"depth", depth}, {"radius", 20.0}},
            {{"max_depth", 30.0}});
      return run(0.1);
    };
    EXPECT_EQ(dive(30), Status::Running) << type;
    EXPECT_EQ(dive(30.5), Status::Failure) << type;
    EXPECT_EQ(faults, std::vector<std::string>{
                          "a depth of 30.5 m is too deep: this vehicle goes to 30 m at most"});
    EXPECT_FALSE(seen.contains("autopilot.speed") || seen.contains("autopilot.depth")) << type;
  }
}

TEST_F(Behaviors, MoveToWaypointWarnsAtOnceOfACurrentThatSetsItAsideAndOnlyOnce) {
  const LocalPosition2D target{.north = 50, .east = 0};
  const std::vector<std::string> warning{
      "the current is too strong to reach the target at this speed"};
  // Part of this one points at the target, but it carries the vehicle past.
  start("LocalMoveToWaypoint", {{"target", target}, {"depth", 0.0}},
        {{"current", Floats{0.6, 1.04}}});
  EXPECT_EQ(run(0.1), Status::Running);
  EXPECT_EQ(faults, warning);
  faults.clear();
  // As fast as the vehicle, so that it is on the brink all the time.
  start("LocalMoveToWaypoint", {{"target", target}, {"depth", 0.0}}, {{"current", Floats{0, 1}}});
  EXPECT_EQ(run(300), Status::Running);
  EXPECT_EQ(faults, warning);
}

TEST_F(Behaviors, MoveToWaypointDoesNotWarnOfACurrentThatTheVehicleBeats) {
  // The vehicle never goes slower than 0.7 m/s, whatever the mission asks for.
  start("LocalMoveToWaypoint",
        {{"target", LocalPosition2D{.north = 0, .east = -30}}, {"depth", 0.0}, {"speed", 0.2}},
        torpedo(0.3));
  EXPECT_EQ(run(300), Status::Success);
  // Over the target it waits for the dive, wherever the current sets it.
  start("LocalMoveToWaypoint", {{"target", LocalPosition2D{}}, {"depth", 10.0}, {"radius", 50.0}},
        {{"current", Floats{0, 1.2}}});
  EXPECT_EQ(run(5), Status::Running);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, DriftAndLoiterSayOnceThatTheCurrentIsTooStrongToHoldAPlace) {
  const std::map<std::string, std::string> said{
      {"LocalDrift", "the current is too strong to come back to the area at this speed"},
      {"LocalLoiter", "the current is too strong to hold the circle at this speed"}};
  for (const auto& [type, what] : said) {
    for (const double radius : {10.0, 100.0}) {  // for Loiter, too tight a turn as well, and not
      faults.clear();
      start(type,
            {{"center", LocalPosition2D{}}, {"depth", 0.0}, {"radius", radius}, {"speed", 0.5}},
            {{"current", Floats{0, 0.8}}});
      EXPECT_EQ(run(120), Status::Running);
      EXPECT_EQ(faults, std::vector<std::string>{what}) << type << " " << radius;
    }
  }
}

TEST_F(Behaviors, DriftAndLoiterJudgeTheCurrentByTheSlowestTheVehicleGoes) {
  for (const char* type : {"LocalDrift", "LocalLoiter"}) {  // told 0.5 m/s, it goes 0.7
    start(type, {{"center", LocalPosition2D{}}, {"depth", 0.0}, {"radius", 100.0}, {"speed", 0.5}},
          torpedo(0.6));
    EXPECT_EQ(run(10), Status::Running);
    EXPECT_EQ(faults, std::vector<std::string>{}) << type;
  }
}

TEST_F(Behaviors, MoveToWaypointIsNotAtADepthForBeingNearItOverTheGround) {
  start("LocalMoveToWaypoint", {{"target", LocalPosition2D{}}, {"depth", 1.5}, {"radius", 5.0}});
  EXPECT_EQ(run(0.5), Status::Running);
  EXPECT_EQ(run(5), Status::Success);
  EXPECT_NEAR(at<double>("nav.depth"), 1.5, 1);
  // A radius below 1 m counts in depth too.
  start("LocalMoveToWaypoint", {{"target", LocalPosition2D{}}, {"depth", 0.8}, {"radius", 0.5}});
  EXPECT_EQ(run(0.1), Status::Running);
}

TEST_F(Behaviors, MoveToWaypointReachesEveryPointAroundAVehicleThatMustMoveToTurn) {
  for (const double current : {0.0, 0.3}) {
    for (int place = 0; place < 48; ++place) {  // 4 to 24 m away, on 8 bearings
      const double away = 4 + (place * 0.43);
      const double bearing = place * std::numbers::pi / 4;
      const LocalPosition2D target{.north = away * std::cos(bearing),
                                   .east = away * std::sin(bearing)};
      start("LocalMoveToWaypoint",
            {{"target", target}, {"depth", 8.0}, {"speed", place % 2 == 0 ? 0.5 : 1.5}},
            torpedo(current));
      EXPECT_EQ(run(200, [&] { EXPECT_GE(at<double>("autopilot.speed"), 0.7); }), Status::Success)
          << target.north << ", " << target.east << " in " << current << " m/s";
      EXPECT_LE(range(target), 2);
      EXPECT_NEAR(at<double>("nav.depth"), 8, 1);
    }
  }
}

TEST_F(Behaviors, DriftDivesAndComesBackOnAVehicleThatMustMoveToTurn) {
  const LocalPosition2D center{.north = 0, .east = 0};
  start("LocalDrift", {{"center", center}, {"depth", 5.0}, {"radius", 20.0}}, torpedo(0.3));
  run(60);
  EXPECT_NEAR(at<double>("nav.depth"), 5, 1);  // which it cannot reach with its propeller off
  double farthest = 0;
  int stopped = 0;
  EXPECT_EQ(run(900,
                [&] {
                  farthest = std::max(farthest, range(center));
                  const auto speed = at<double>("autopilot.speed");
                  EXPECT_TRUE(speed == 0 || speed >= 0.7) << speed;
                  stopped += static_cast<int>(speed == 0);
                }),
            Status::Running);
  EXPECT_LT(farthest, 20 + 16);  // the edge and, facing away from the center, a turn
  EXPECT_GT(stopped, 9000 / 2);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, LoiterHoldsAPlaceUnderWaterOnAVehicleThatFloatsUpWhenItStops) {
  const LocalPosition2D center{.north = 20, .east = 0};
  for (const double current : {0.0, 0.27}) {  // the demo's is 0.27
    Settings ocean = torpedo(current);
    ocean.emplace("rise_rate", 0.15);
    start("LocalLoiter", {{"center", center}, {"depth", 5.0}, {"radius", 16.0}}, ocean);
    run(60);  // the dive
    EXPECT_EQ(run(600,
                  [&] {
                    EXPECT_NEAR(at<double>("nav.depth"), 5, 1);
                    EXPECT_LT(range(center), 16.5);
                  }),
              Status::Running);
    EXPECT_EQ(faults, std::vector<std::string>{});
  }
}

TEST_F(Behaviors, DriftDivesAtRestOnAVehicleThatCan) {
  start("LocalDrift", {{"center", LocalPosition2D{}}, {"depth", 5.0}, {"radius", 20.0}});
  EXPECT_EQ(run(15, [&] { EXPECT_EQ(at<double>("autopilot.speed"), 0); }), Status::Running);
  EXPECT_EQ(at<double>("nav.depth"), 5);
}

TEST_F(Behaviors, DriftHoldsASmallAreaAtSpeed) {
  const LocalPosition2D center{.north = 0, .east = 0};
  start("LocalDrift", {{"center", center}, {"depth", 0.0}, {"radius", 2.0}, {"speed", 2}},
        {{"current", Floats{0, 0.3}}});
  EXPECT_EQ(run(300, [&] { EXPECT_LT(range(center), 2.5); }), Status::Running);
}

TEST_F(Behaviors, LoiterSlowsDownForACircleInACurrentAndWarnsOfOneItCannotHold) {
  const LocalPosition2D center{.north = 0, .east = 0};
  start("LocalLoiter", {{"center", center}, {"depth", 0.0}, {"radius", 10.0}, {"speed", 2}},
        {{"current", Floats{0, 0.3}}});
  run(200);
  EXPECT_EQ(run(200, [&] { EXPECT_NEAR(range(center), 10, 0.2); }), Status::Running);
  EXPECT_EQ(faults, std::vector<std::string>{});
  // Wide enough in still water, but the vehicle cannot turn as fast as this current asks.
  const std::vector<std::string> too_tight{
      "the vehicle cannot turn tight enough for this circle in this current: make it wider"};
  start("LocalLoiter", {{"center", center}, {"depth", 0.0}, {"radius", 10.0}}, torpedo(0.3));
  EXPECT_EQ(run(100), Status::Running);
  EXPECT_EQ(faults, too_tight);
  // Nor is it the current's fault that 2 m slows the vehicle to 0.35 m/s, below the current.
  faults.clear();
  start("LocalLoiter", {{"center", center}, {"depth", 0.0}, {"radius", 2.0}, {"speed", 1.0}},
        {{"current", Floats{0, 0.5}}});
  EXPECT_EQ(run(100), Status::Running);
  EXPECT_EQ(faults, too_tight);
}

TEST_F(Behaviors, LoiterTurnsOnTheSpotBeforeItSetsOutTheWrongWay) {
  start("LocalLoiter", {{"center", LocalPosition2D{.north = -40, .east = 0}}, {"depth", 0.0}});
  EXPECT_EQ(run(5, [&] { EXPECT_LT(at<double>("autopilot.speed"), 0.01); }), Status::Running);
}

TEST_F(Behaviors, LoiterFliesNoFasterThanItsCircleAllowsAndRefusesOneTooTight) {
  const LocalPosition2D center{.north = 0, .east = 0};
  start("LocalLoiter",
        {{"center", center}, {"depth", 0.0}, {"radius", 10.0}, {"speed", 2}, {"clockwise", false}},
        torpedo(0));
  run(200);
  EXPECT_NEAR(at<double>("autopilot.speed"), 0.87, 0.01);  // 10 m at 5 degrees/s
  const auto yaw = at<double>("nav.yaw");
  EXPECT_EQ(run(5, [&] { EXPECT_NEAR(range(center), 10, 0.5); }), Status::Running);
  EXPECT_NEAR(std::remainder(at<double>("nav.yaw") - yaw, kTurn), -5 * 0.0873, 1 * kDegree);

  start("LocalLoiter", {{"center", center}, {"depth", 0.0}, {"radius", 8.0}}, torpedo(0));
  EXPECT_EQ(run(1), Status::Failure);
  EXPECT_EQ(faults, std::vector<std::string>{
                        "a radius of 8 m is too tight: this vehicle needs at least 8.1 m to turn"});
  // The radius it names does fit.
  start("LocalLoiter", {{"center", center}, {"depth", 0.0}, {"radius", 8.1}}, torpedo(0));
  EXPECT_EQ(run(1), Status::Running);
}

// The surface build of the behaviors, on the surface build of the simulator.
struct SurfaceBehaviors : Behaviors {
  SurfaceBehaviors() : Behaviors{{SURFACE_SIM_DIR, SURFACE_PLUGIN_DIR, BATTERY_DIR}} {}
};

TEST_F(SurfaceBehaviors, FlyWithoutADepth) {
  const LocalPosition2D target{.north = 50, .east = 30};
  start("LocalMoveToWaypoint", {{"target", target}, {"speed", 2.0}}, {{"current", Floats{0, 0.3}}});
  EXPECT_EQ(run(120), Status::Success);
  EXPECT_LE(range(target), 2);
  for (const char* type : {"LocalDrift", "LocalLoiter"}) {
    start(type, {{"center", target}, {"radius", 10.0}}, {{"start", target}});
    EXPECT_EQ(run(60), Status::Running);
    EXPECT_LT(range(target), 12);
  }
  EXPECT_FALSE(seen.contains("nav.depth") || seen.contains("autopilot.depth"));
  EXPECT_EQ(faults, std::vector<std::string>{});
}

// Vehicles whose local frames have different zeros, sent to one place on the Earth.
constexpr marine::GeoPosition2D kZero{.latitude = 41.505, .longitude = -71.295};
constexpr marine::GeoPosition2D kPlace{.latitude = 41.5072, .longitude = -71.2928};
double metres_from_place(const Behaviors& fleet) {
  const auto way = marine::to_local(fleet.at<marine::GeoPosition2D>("nav.geo_position"), kPlace);
  return std::hypot(way.north, way.east);
}

TEST_F(Behaviors, APlaceInDegreesIsReachedUnderWater) {
  start("GlobalMoveToWaypoint", {{"target", kPlace}, {"depth", 5.0}, {"speed", 2.0}},
        {{"geo_origin", kZero}, {"current", Floats{0, 0.3}}});
  EXPECT_EQ(run(400), Status::Success);
  EXPECT_LE(metres_from_place(*this), 2);
  for (const char* type : {"GlobalDrift", "GlobalLoiter"}) {
    start(type, {{"center", kPlace}, {"radius", 10.0}, {"depth", 0.0}},
          {{"geo_origin", kPlace}, {"current", Floats{0, 0.3}}});
    EXPECT_EQ(run(120), Status::Running);
    EXPECT_LT(metres_from_place(*this), 13) << type;
  }
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(SurfaceBehaviors, APlaceInDegreesIsReachedFromAnotherZeroAndFarFromIt) {
  const LocalPosition2D start_at{.north = 5000, .east = 5000};
  start("GlobalMoveToWaypoint", {{"target", kPlace}, {"speed", 2.0}},
        {{"geo_origin", marine::to_geo(kPlace, {.north = -8000, .east = -5000})},
         {"start", start_at}});
  EXPECT_EQ(run(2000), Status::Success);
  EXPECT_LE(metres_from_place(*this), 2);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, APlaceInDegreesFailsWhereThePlatformDoesNotKnowWhereItIs) {
  start("GlobalMoveToWaypoint", {{"target", kPlace}, {"depth", 0.0}});
  EXPECT_EQ(run(1), Status::Failure);
  ASSERT_EQ(faults.size(), 1);
  EXPECT_TRUE(faults.front().contains("'position' has no value")) << faults.front();
}

TEST_F(Behaviors, APlaceInDegreesIsWholeAndOnTheEarth) {
  const auto errors = [this](const Value& place) {
    const NodeDef node{.type = "GlobalMoveToWaypoint",
                       .ports = {{"target", place}, {"depth", 0.0}},
                       .children = {}};
    const auto tree = compile({.name = "place", .keys = {}, .root = node}, registry);
    return tree ? std::vector<std::string>{} : tree.error();
  };
  const auto accepts = [&](const marine::GeoPosition2D& place) { return errors(place).empty(); };
  // As a mission file gives it with a field left out: 0 would be a place far away.
  EXPECT_EQ(errors(Record{{"latitude", 41.5}}),
            std::vector<std::string>{"node 1 (GlobalMoveToWaypoint): port 'target' must be a place "
                                     "whose 'longitude' is from -180 to 180"});
  EXPECT_EQ(errors(Record{{"longitude", -71.3}}),
            std::vector<std::string>{"node 1 (GlobalMoveToWaypoint): port 'target' must be a place "
                                     "whose 'latitude' is from -90 to 90"});
  const double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_TRUE(accepts(kPlace));
  EXPECT_FALSE(accepts({.latitude = -90.1, .longitude = 0}));
  EXPECT_FALSE(accepts({.latitude = 0, .longitude = 288.7}));
  EXPECT_FALSE(accepts({.latitude = nan, .longitude = 0}));
  EXPECT_FALSE(accepts({.latitude = 0, .longitude = nan}));
}

TEST_F(SurfaceBehaviors, RefuseADepthInsteadOfIgnoringIt) {
  const NodeDef node{.type = "LocalMoveToWaypoint",
                     .ports = {{"target", LocalPosition2D{}}, {"depth", 5.0}},
                     .children = {}};
  const auto tree = compile({.name = "deep", .keys = {}, .root = node}, registry);
  ASSERT_FALSE(tree.has_value());
  EXPECT_EQ(tree.error(), std::vector<std::string>{
                              "node 1 (LocalMoveToWaypoint): port 'depth' must be left out: a "
                              "surface vehicle has no depth"});
  // A key's value is seen only as the behavior reads it.
  start("LocalMoveToWaypoint",
        {{"target", LocalPosition2D{.north = 9, .east = 9}}, {"depth", Ref{"nav.speed"}}});
  EXPECT_EQ(run(1), Status::Failure);
  EXPECT_FALSE(seen.contains("autopilot.speed"));
}

// The underwater behaviors where nothing reports a depth: refused, not flown without one.
struct NoDepthSensor : Behaviors {
  NoDepthSensor() : Behaviors{{SURFACE_SIM_DIR, PLUGIN_DIR}} {}
};

TEST_F(NoDepthSensor, TheUnderwaterBehaviorsNeverCompile) {
  for (const auto& [type, place] :
       std::map<std::string, std::string>{{"LocalMoveToWaypoint", "target"},
                                          {"LocalDrift", "center"},
                                          {"LocalLoiter", "center"}}) {
    const NodeDef node{.type = type,
                       .ports = {{place, LocalPosition2D{}}, {"depth", 5.0}, {"radius", 5.0}},
                       .children = {}};
    const auto tree = compile({.name = "blind", .keys = {}, .root = node}, registry);
    ASSERT_FALSE(tree.has_value()) << type;
    const std::string where = "node 1 (" + type + "): port ";
    EXPECT_EQ(tree.error(),
              (std::vector<std::string>{
                  where + "'vehicle_depth' needs key 'nav.depth', which nothing declares",
                  where + "'depth_setpoint' needs key 'autopilot.depth', which nothing declares"}));
  }
}

// Loiter under the guard, as a mission would fly it.
NodeDef guarded(double reserve) {
  return {
      .type = "Sequence",
      .ports = {{"memory", false}},
      .children = {{.type = "PlatformReady", .ports = {{"reserve", reserve}}, .children = {}},
                   {.type = "LocalLoiter",
                    .ports = {{"center", LocalPosition2D{.north = 0, .east = 20}}, {"depth", 0.0}},
                    .children = {}}}};
}

TEST_F(Behaviors, PlatformReadyFailsTheMissionWhenTheOperatorStopsTheVehicle) {
  start(guarded(0), {{"stop_at", 20.0}});
  EXPECT_EQ(run(19), Status::Running);
  EXPECT_GT(at<double>("nav.speed"), 0.4);
  EXPECT_EQ(run(5), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 20, 0.25);
  EXPECT_FALSE(at<bool>("autopilot.engaged"));
  for (int idle = 0; idle < 50; ++idle) {
    EXPECT_EQ(engine->tick(++ticks * 0.1), std::nullopt);
  }
  EXPECT_EQ(at<double>("nav.speed"), 0);  // halted
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(Behaviors, PlatformReadyFailsTheMissionAtTheBatteryReserve) {
  start(guarded(0.5), {{"battery_wh", 1.0}});  // 30 W or so: half of 1 Wh lasts about a minute
  EXPECT_EQ(run(30), Status::Running);
  EXPECT_EQ(run(120), Status::Failure);
  EXPECT_NEAR(at<double>("engineering.battery"), 0.5, 0.01);
  EXPECT_TRUE(at<bool>("autopilot.engaged"));  // the vehicle can still be flown home
}

// A behavior under a guard, which is asked every tick.
NodeDef under(NodeDef guard, NodeDef behavior) {
  return {.type = "Sequence",
          .ports = {{"memory", false}},
          .children = {std::move(guard), std::move(behavior)}};
}
NodeDef inside(const uuv::DepthBand& band) {
  return {.type = "InsideDepthBand", .ports = {{"band", band}}, .children = {}};
}
NodeDef dive_to(double depth) {
  return {.type = "LocalMoveToWaypoint",
          .ports = {{"target", LocalPosition2D{}}, {"depth", depth}},
          .children = {}};
}

TEST_F(Behaviors, InsideDepthBandFailsTheMissionAsItLeavesTheBand) {
  start(under(inside({.shallowest = {}, .deepest = 4}), dive_to(10)));
  EXPECT_EQ(run(7), Status::Running);  // at 0.5 m/s
  EXPECT_EQ(run(60), Status::Failure);
  EXPECT_NEAR(at<double>("nav.depth"), 4, 0.15);

  start(under(inside({.shallowest = 3, .deepest = 9}), dive_to(0)), {{"depth", 8.0}});
  EXPECT_EQ(run(9), Status::Running);
  EXPECT_EQ(run(60), Status::Failure);
  EXPECT_NEAR(at<double>("nav.depth"), 3, 0.15);

  start(under(inside({.shallowest = 3, .deepest = 9}), dive_to(5)), {{"depth", 8.0}});
  EXPECT_EQ(run(60), Status::Success);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

// A surface vehicle has a battery too, and the same plugin.
TEST_F(SurfaceBehaviors, BatteryAboveReserveFailsTheMissionAtTheReserve) {
  start(under({.type = "BatteryAboveReserve", .ports = {{"reserve", 0.5}}, .children = {}},
              {.type = "LocalLoiter", .ports = {{"center", LocalPosition2D{}}}, .children = {}}),
        {{"battery_wh", 1.0}});
  EXPECT_EQ(run(30), Status::Running);
  EXPECT_EQ(run(120), Status::Failure);
  EXPECT_NEAR(at<double>("engineering.battery"), 0.5, 0.01);
  EXPECT_EQ(faults, std::vector<std::string>{});
}

// Unlike PlatformReady, it does not ask who is in control.
TEST_F(Behaviors, BatteryAboveReserveHoldsWhenTheOperatorStopsTheVehicle) {
  start(under({.type = "BatteryAboveReserve", .ports = {{"reserve", 0.5}}, .children = {}},
              dive_to(10)),
        {{"stop_at", 5.0}});
  EXPECT_EQ(run(30), Status::Running);
  EXPECT_FALSE(at<bool>("autopilot.engaged"));
}
}  // namespace
