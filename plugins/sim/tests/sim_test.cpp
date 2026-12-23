#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/registry.hpp"
#include "sim/target.hpp"
#include "uuv/platform.hpp"

extern "C" void poseidon_register(poseidon::Registry& registry);

namespace {
using marine::GeoPosition2D;
using marine::LocalPosition2D;
using poseidon::Settings;
using poseidon::Value;
using Floats = std::vector<double>;

constexpr double kDegree = std::numbers::pi / 180;
constexpr double kEast = std::numbers::pi / 2;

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
    return poseidon::from_value<T>(seen.find(key)->second);
  }
  [[nodiscard]] LocalPosition2D position() const { return at<LocalPosition2D>("nav.position"); }
  [[nodiscard]] double depth() const { return at<double>("nav.depth"); }
};

struct SimTest : testing::Test {
  SimTest() { poseidon_register(registry); }

  void make(const Settings& settings = {}) {
    sim = registry.ios().front().make(world, settings);
    sim->send(world);
  }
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
  sim = manifest.make(world, {{"start", LocalPosition2D{.north = 5, .east = 6}},
                              {"depth", 7},
                              {"seabed", 30},
                              {"yaw", 1},
                              {"geo_origin", GeoPosition2D{.latitude = 60, .longitude = 5}}});
  for (const poseidon::Key& key : manifest.telemetry) {
    if (key.name == "detector.contact") {
      EXPECT_FALSE(world.seen.contains(key.name));
      continue;
    }
    ASSERT_TRUE(world.seen.contains(key.name)) << key.name;
    EXPECT_EQ(poseidon::coerce(world.seen.at(key.name), key.type), world.seen.at(key.name))
        << key.name;
  }
  EXPECT_EQ(world.position(), (LocalPosition2D{.north = 5, .east = 6}));
  EXPECT_EQ(world.depth(), 7);
  EXPECT_EQ(world.at<double>("nav.yaw"), 1);
  EXPECT_FALSE(world.at<bool>("comms.connected"));
  make({{"yaw", -kEast}});
  EXPECT_DOUBLE_EQ(world.at<double>("nav.yaw"), 3 * kEast);
}

TEST_F(SimTest, SaysWhatItCanDoAndDoesNoMore) {
  make({{"min_speed", 0.7}, {"max_speed", 1.5}, {"yaw_rate", 0.1}, {"max_depth", 20.0}});
  EXPECT_EQ(world.at<marine::PlatformSpec>("platform.spec"),
            (marine::PlatformSpec{.type = marine::VehicleType::Underwater,
                                  .min_speed = 0.7,
                                  .max_speed = 1.5,
                                  .yaw_rate = 0.1,
                                  .max_depth = 20}));
  world.commanded = {{"autopilot.speed", 5.0}, {"autopilot.depth", 50.0}};
  run(60);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 1.5);
  EXPECT_DOUBLE_EQ(world.depth(), 20);
}

TEST_F(SimTest, MeasuresItsHeightAboveTheSeabedAndStopsThere) {
  make({{"seabed", 12.0}, {"depth", 2.0}});
  EXPECT_DOUBLE_EQ(world.at<double>("nav.altitude"), 10);
  world.commanded = {{"autopilot.depth", 50.0}};
  run(60);
  EXPECT_DOUBLE_EQ(world.depth(), 12);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.altitude"), 0);

  world = {};
  make();
  EXPECT_FALSE(world.seen.contains("nav.altitude"));
}

TEST_F(SimTest, DrivesAlongTheCommandedYawAtTheCommandedSpeed) {
  make({{"yaw", kEast}});
  world.commanded = {{"autopilot.yaw", kEast}, {"autopilot.speed", 1.0}};
  run(60);
  EXPECT_NEAR(world.position().east, 59, 0.1);
  EXPECT_NEAR(world.position().north, 0, 1e-9);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 1);

  world.commanded["autopilot.speed"] = 9.0;
  run(10);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 2);
}

TEST_F(SimTest, ReportsWhereItIsOnTheEarthFromTheOriginItIsGiven) {
  const GeoPosition2D origin{.latitude = 60, .longitude = 5};
  make({{"geo_origin", origin}, {"start", LocalPosition2D{.north = 100, .east = 0}}});
  world.commanded = {{"autopilot.speed", 1.0}};
  run(30);
  EXPECT_GT(world.position().north, 120);
  EXPECT_EQ(world.at<GeoPosition2D>("nav.geo_position"), marine::to_geo(origin, world.position()));

  world = {};
  make();
  EXPECT_FALSE(world.seen.contains("nav.geo_position"));
}

TEST_F(SimTest, TurnsTheShortWayAtALimitedRate) {
  make({{"yaw", 350 * kDegree}});
  world.commanded = {{"autopilot.yaw", 20 * kDegree}};
  run(1);
  EXPECT_NEAR(std::sin(world.at<double>("nav.yaw")), 0, 1e-9);
  run(5);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.yaw"), 20 * kDegree);
}

TEST_F(SimTest, BelowItsSlowestSteeringSpeedItNeitherTurnsNorDivesButComesUp) {
  make({{"min_speed", 0.7}, {"depth", 2.0}, {"current", Floats{0.1, -0.2}}});
  EXPECT_EQ(world.at<marine::Velocity2D>("nav.current"),
            (marine::Velocity2D{.north = 0.1, .east = -0.2}));
  world.commanded = {{"autopilot.yaw", kEast}, {"autopilot.speed", 0.6}, {"autopilot.depth", 5.0}};
  run(10);
  EXPECT_EQ(world.at<double>("nav.yaw"), 0);
  EXPECT_EQ(world.depth(), 2);
  world.commanded["autopilot.speed"] = 0.7;
  run(10);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.yaw"), kEast);
  EXPECT_DOUBLE_EQ(world.depth(), 5);
  world.commanded = {};
  run(15);
  EXPECT_DOUBLE_EQ(world.depth(), 0);
}

TEST_F(SimTest, WithARiseRateItFloatsUpWhileItIsTooSlowToDive) {
  make({{"min_speed", 0.7}, {"rise_rate", 0.1}, {"depth", 3.0}});
  world.commanded = {{"autopilot.speed", 0.6}, {"autopilot.depth", 3.0}};
  run(10);
  EXPECT_NEAR(world.depth(), 2, 1e-9);
  world.commanded["autopilot.speed"] = 0.7;
  run(10);
  EXPECT_NEAR(world.depth(), 3, 1e-9);
  world.commanded = {};
  run(60);
  EXPECT_EQ(world.depth(), 0);
}

TEST_F(SimTest, ASetpointThatIsNotANumberCountsAsNotCommanded) {
  make({{"depth", 5.0}});
  world.commanded = {{"autopilot.yaw", kEast}, {"autopilot.speed", 1.0}};
  run(3);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  world.commanded = {{"autopilot.yaw", nan}, {"autopilot.speed", inf}, {"autopilot.depth", nan}};
  run(3);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.yaw"), 30 * kDegree);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 0);
  EXPECT_NEAR(world.depth(), 2, 1e-9);
  EXPECT_TRUE(std::isfinite(world.position().north) && std::isfinite(world.position().east));
}

TEST_F(SimTest, DivesAndLosesItsRadioThenSurfacesWithThePayloadOffWhenNobodyCommands) {
  make();
  world.commanded = {{"autopilot.depth", 10.0}, {"payload.enable", true}};
  run(30);
  EXPECT_DOUBLE_EQ(world.depth(), 10);
  EXPECT_FALSE(world.at<bool>("comms.connected"));
  EXPECT_TRUE(world.at<bool>("payload.active"));

  world.commanded = {};
  run(30);
  EXPECT_DOUBLE_EQ(world.depth(), 0);
  EXPECT_TRUE(world.at<bool>("comms.connected"));
  EXPECT_FALSE(world.at<bool>("payload.active"));
}

TEST_F(SimTest, EachCommandThatNobodyHoldsIsSafeOnItsOwn) {
  make({{"depth", 5.0}});
  world.commanded = {{"autopilot.speed", 1.0}, {"autopilot.depth", 5.0}, {"payload.enable", true}};
  run(5);
  world.commanded = {{"autopilot.yaw", kEast}, {"autopilot.depth", 5.0}};
  run(9);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.yaw"), kEast);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 0);
  EXPECT_DOUBLE_EQ(world.depth(), 5);
  EXPECT_FALSE(world.at<bool>("payload.active"));
}

TEST_F(SimTest, DriftsWithTheCurrentWhenNothingIsCommanded) {
  make({{"current", Floats{0, 0.5}}});
  run(10);
  EXPECT_NEAR(world.position().east, 5, 1e-9);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 0.5);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.yaw"), 0);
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

  run(40);
  EXPECT_EQ(world.at<double>("engineering.battery"), 0);
  EXPECT_FALSE(world.at<bool>("autopilot.engaged"));
  const LocalPosition2D stopped = world.position();
  EXPECT_EQ(world.depth(), 0);
  run(10);
  EXPECT_EQ(world.position(), stopped);
}

TEST_F(SimTest, TheOperatorsStopHaltsAndSurfacesTheVehicleWhateverIsCommanded) {
  make({{"depth", 3.0}, {"stop_at", 5.0}});
  world.commanded = {{"autopilot.speed", 1.0}, {"autopilot.depth", 3.0}};
  run(4.9);
  EXPECT_TRUE(world.at<bool>("autopilot.engaged"));
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 1);
  run(0.1);
  EXPECT_FALSE(world.at<bool>("autopilot.engaged"));
  run(8);
  EXPECT_EQ(world.at<double>("nav.speed"), 0);
  const LocalPosition2D stopped = world.position();
  EXPECT_EQ(world.depth(), 0);
  run(10);
  EXPECT_EQ(world.position(), stopped);
  EXPECT_FALSE(world.at<bool>("autopilot.engaged"));
}

TEST_F(SimTest, TheSameTicksGiveTheSameTrack) {
  const auto mission = [this] {
    world = {};
    make({{"current", Floats{0.1, -0.2}}});
    world.commanded = {{"autopilot.yaw", 135 * kDegree}, {"autopilot.speed", 1.5}};
    run(30);
    world.commanded = {{"autopilot.yaw", 300 * kDegree}, {"autopilot.depth", 4.0}};
    run(30);
    return world.seen;
  };
  const auto first = mission();
  EXPECT_EQ(mission(), first);
  const auto end = from_value<LocalPosition2D>(first.at("nav.position"));
  EXPECT_NEAR(end.north, -9.451640, 1e-6);
  EXPECT_NEAR(end.east, 21.066513, 1e-6);
  EXPECT_NEAR(std::get<double>(first.at("nav.depth")), 4, 1e-6);
}

TEST_F(SimTest, RefusesAnAngleInDegrees) {
  EXPECT_THROW(make({{"heading", 90.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"yaw", 90.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"yaw_rate", 10.0}}), std::invalid_argument);
}

TEST_F(SimTest, RefusesASettingItDoesNotKnowOrOfTheWrongShape) {
  EXPECT_THROW(make({{"curent", Floats{0, 0.5}}}), std::invalid_argument);
  EXPECT_THROW(make({{"current", 0.5}}), std::invalid_argument);
  try {
    make({{"start", Floats{0, 0, 0}}});
    ADD_FAILURE();
  } catch (const std::invalid_argument& refusal) {
    EXPECT_STREQ(refusal.what(),
                 "sim: setting 'start' holds a list, not the marine.LocalPosition2D wanted: "
                 "its fields are north, east");
  }
  EXPECT_THROW(make({{"current", Floats{0.5}}}), std::invalid_argument);
  const auto platform =
      poseidon::io_settings_from_yaml("sim: { geo_origin: { latitude: 41.5 } }").value();
  try {
    make(platform.at("sim"));
    ADD_FAILURE();
  } catch (const std::invalid_argument& refusal) {
    EXPECT_STREQ(refusal.what(), "sim: setting 'geo_origin' field 'longitude' is required");
  }
  for (const char* rate :
       {"depth", "max_speed", "min_speed", "max_depth", "acceleration", "yaw_rate", "dive_rate",
        "rise_rate", "battery", "battery_wh", "hotel_w", "payload_w", "propulsion_w"}) {
    EXPECT_THROW(make({{rate, -1.0}}), std::invalid_argument) << rate;
  }
  EXPECT_THROW(make({{"battery", 5.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"battery_wh", 0.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"max_speed", 0.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"yaw_rate", 0.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"min_speed", 3.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"depth", 21.0}, {"max_depth", 20.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"seabed", 0.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"seabed", -5.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"depth", 21.0}, {"seabed", 20.0}}), std::invalid_argument);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_THROW(make({{"yaw", nan}}), std::invalid_argument);
  EXPECT_THROW(make({{"start", LocalPosition2D{.north = 0, .east = nan}}}), std::invalid_argument);
  EXPECT_THROW(make({{"current", Floats{nan, 0}}}), std::invalid_argument);
  EXPECT_THROW(make({{"geo_origin", GeoPosition2D{.latitude = 90, .longitude = 0}}}),
               std::invalid_argument);
  EXPECT_THROW(make({{"target", 5.0}}), std::invalid_argument);
  const GeoPosition2D here{.latitude = 60, .longitude = 5};
  for (const sim::Target& target : {sim::Target{}, sim::Target{.center = here, .speed = nan}}) {
    EXPECT_THROW(make({{"geo_origin", here}, {"detector_range", 50.0}, {"target", target}}),
                 std::invalid_argument);
  }
}

TEST_F(SimTest, RefusesASettingThatHasNoEffectWithoutAnother) {
  const GeoPosition2D here{.latitude = 60, .longitude = 5};
  const sim::Target target{.center = here};
  const std::vector<std::pair<poseidon::Settings, std::string>> refused{
      {{{"geo_origin", here}, {"detector_range", 50.0}},
       "sim: setting 'detector_range' needs a 'target'"},
      {{{"geo_origin", here}, {"target", target}},
       "sim: setting 'target' needs a 'detector_range' above 0"},
      {{{"detector_range", 50.0}, {"target", target}},
       "sim: setting 'target' needs a 'geo_origin'"},
      {{{"rise_rate", 0.1}}, "sim: setting 'rise_rate' needs a 'min_speed' above 0"},
  };
  for (const auto& [settings, words] : refused) {
    try {
      make(settings);
      ADD_FAILURE() << words;
    } catch (const std::invalid_argument& refusal) {
      EXPECT_EQ(refusal.what(), words);
    }
  }
}

struct SurfaceSimTest : SimTest {
  SurfaceSimTest() {
    registry = {};
    EXPECT_EQ(poseidon::load_plugins(SURFACE_DIR, registry), std::vector<std::string>{});
  }
};

TEST_F(SurfaceSimTest, HasTheKeysOfTheMarineDomainAndNoDepth) {
  const poseidon::IoManifest& manifest = registry.ios().front();
  EXPECT_EQ(manifest.name, "sim");
  EXPECT_EQ(manifest.commands.size(), marine::platform().commands.size());
  EXPECT_EQ(manifest.telemetry.size(), (marine::platform() + marine::detector()).telemetry.size());
  make({{"geo_origin", GeoPosition2D{.latitude = 60, .longitude = 5}}});
  EXPECT_EQ(world.seen.size(), marine::platform().telemetry.size());
  for (const poseidon::Key& key : marine::platform().telemetry) {
    EXPECT_TRUE(world.seen.contains(key.name)) << key.name;
  }
  EXPECT_TRUE(world.at<bool>("comms.connected"));
  EXPECT_THROW(make({{"depth", 0.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"dive_rate", 1.0}}), std::invalid_argument);
  EXPECT_THROW(make({{"seabed", 20.0}}), std::invalid_argument);
}

TEST_F(SurfaceSimTest, SaysThatItCannotDive) {
  make();
  const auto spec = world.at<marine::PlatformSpec>("platform.spec");
  EXPECT_EQ(spec.type, marine::VehicleType::Surface);
  EXPECT_EQ(spec.max_depth, std::nullopt);
}

TEST_F(SurfaceSimTest, ReportsTheTargetInRange) {
  const GeoPosition2D here{.latitude = 60, .longitude = 5};
  make({{"geo_origin", here}, {"target", sim::Target{.center = here}}, {"detector_range", 50.0}});
  run(1);
  const auto contact = world.at<marine::Contact>("detector.contact");
  EXPECT_NE(contact.position, here);
  EXPECT_EQ(contact.speed, 0.5);
}

TEST_F(SurfaceSimTest, TheOperatorsStopHaltsItWhateverIsCommanded) {
  make({{"stop_at", 5.0}});
  world.commanded = {{"autopilot.speed", 1.0}};
  run(4.9);
  EXPECT_DOUBLE_EQ(world.at<double>("nav.speed"), 1);
  run(5);
  EXPECT_EQ(world.at<double>("nav.speed"), 0);
  EXPECT_FALSE(world.at<bool>("autopilot.engaged"));
}

TEST_F(SimTest, SeesTheTargetFromBelow) {
  const auto platform = poseidon::io_settings_from_yaml(R"(
sim:
  geo_origin: { latitude: 60, longitude: 5 }
  depth: 100
  detector_range: 50
  target: { center: { latitude: 60, longitude: 5 }, starts: 2200-01-01T00:00:00Z }
)");
  ASSERT_TRUE(platform.has_value()) << platform.error().front();
  make(platform->at("sim"));
  EXPECT_EQ(world.depth(), 100);
  const auto contact = world.at<marine::Contact>("detector.contact");
  EXPECT_EQ(contact.position, (GeoPosition2D{.latitude = 60, .longitude = 5}));
  EXPECT_EQ(contact.speed, 0);
}

struct Cruise : poseidon::Action {
  poseidon::Out<double> speed{this, "speed", "", poseidon::Ref{"autopilot.speed"}};
  poseidon::Out<double> depth{this, "depth", "", poseidon::Ref{"autopilot.depth"}};
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    speed.set(ctx, 1.0);
    depth.set(ctx, 5.0);
    return poseidon::Status::Running;
  }
};

TEST_F(SimTest, UnderTheEngineAStopSlowsItInTheNextTickThenItIsStillAndOnTheSurface) {
  registry.add<Cruise>("Cruise", "");
  LocalPosition2D position;
  double depth = 0;
  double speed = 0;
  const auto sink = [&](double /*now*/, const std::vector<poseidon::Event>& events) {
    for (const poseidon::Event& event : events) {
      const auto* written = std::get_if<poseidon::KeyWritten>(&event);
      if (written != nullptr && written->key == "nav.position") {
        position = from_value<LocalPosition2D>(*written->value);
      } else if (written != nullptr && written->key == "nav.depth") {
        depth = std::get<double>(*written->value);
      } else if (written != nullptr && written->key == "nav.speed") {
        speed = std::get<double>(*written->value);
      }
    }
  };
  poseidon::Engine engine{registry, sink, {{"sim", {{"depth", 5.0}}}}};
  const auto fly = [&engine, this](double seconds) {
    for (const int end = world.ticks + static_cast<int>(std::lround(seconds * 10));
         world.ticks < end;) {
      engine.tick(++world.ticks * 0.1);
    }
  };
  auto tree = poseidon::compile(
      {.name = "cruise", .keys = {}, .root = {.type = "Cruise", .ports = {}, .children = {}}},
      registry);
  ASSERT_TRUE(tree.has_value()) << tree.error().front();
  engine.start(*std::move(tree));
  fly(10);
  EXPECT_GT(position.north, 7);
  EXPECT_DOUBLE_EQ(depth, 5);
  EXPECT_DOUBLE_EQ(speed, 1);

  engine.stop();
  fly(0.2);
  EXPECT_LT(speed, 1);
  EXPECT_LT(depth, 5);
  fly(15);
  EXPECT_DOUBLE_EQ(speed, 0);
  EXPECT_DOUBLE_EQ(depth, 0);
}
}  // namespace
