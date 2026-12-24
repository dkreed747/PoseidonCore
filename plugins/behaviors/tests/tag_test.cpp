#include "../src/tag.cpp"  // NOLINT(bugprone-suspicious-include)

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/node_test.hpp"

namespace {
using namespace poseidon;

constexpr GeoPosition2D kZero{.latitude = 41.5, .longitude = -71.3};
constexpr double kEast = std::numbers::pi / 2;

double metres(const GeoPosition2D& here, const GeoPosition2D& there) {
  const LocalPosition2D way = marine::to_local(here, there);
  return std::hypot(way.north, way.east);
}
GeoPosition2D east_of_zero(double east) {
  return marine::to_geo(kZero, {.north = 0, .east = east});
}

struct Tag : testing::Test {
  Tag() { node.set("position", kZero); }
  NodeTest<TagContact> node;
};

TEST_F(Tag, FollowsAContactByItsCourseAndSpeedBetweenReports) {
  node.set("contact", Contact{.id = 7, .position = east_of_zero(50), .course = kEast, .speed = 2});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_LT(metres(node.get<GeoPosition2D>("place"), east_of_zero(50)), 0.3);
  node.expire("contact");
  for (int second = 0; second < 10; ++second) {
    EXPECT_EQ(node.tick(1), Status::Running);
  }
  EXPECT_LT(metres(node.get<GeoPosition2D>("place"), east_of_zero(70)), 0.3);
}

TEST_F(Tag, TakesAContactWithoutACourseForOneThatLiesStill) {
  node.set("contact", Contact{.id = 7, .position = east_of_zero(50)});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(20), Status::Running);
  EXPECT_LT(metres(node.get<GeoPosition2D>("place"), east_of_zero(50)), 1e-6);
}

TEST_F(Tag, TagsOnceItHasBeenNearForLongEnoughWithoutABreak) {
  node.set("contact", Contact{.id = 7, .position = east_of_zero(9)});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(2.5), Status::Running);
  node.set("position", east_of_zero(-3));
  EXPECT_EQ(node.tick(1), Status::Running);
  node.set("position", kZero);
  EXPECT_EQ(node.tick(1), Status::Running);
  EXPECT_EQ(node.tick(2.5), Status::Running);
  EXPECT_FALSE(node.wrote("tagged"));
  EXPECT_EQ(node.tick(1), Status::Success);
  EXPECT_EQ(node.get<Contact>("tagged").id, 7);
}

TEST_F(Tag, CountsAfreshWhenItRunsAgain) {
  node.set("contact", Contact{.id = 7, .position = east_of_zero(9)});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(2), Status::Running);
  node.stop();
  EXPECT_EQ(node.tick(2), Status::Running);
}

TEST_F(Tag, GivesTheTaggedContactWhereItIsNow) {
  node.set("contact", Contact{.id = 7, .position = kZero, .course = kEast, .speed = 2});
  EXPECT_EQ(node.tick(), Status::Running);
  node.expire("contact");
  EXPECT_EQ(node.tick(4), Status::Success);
  const auto tagged = node.get<Contact>("tagged");
  EXPECT_LT(metres(tagged.position, east_of_zero(8)), 0.3);
  EXPECT_EQ(tagged.course, kEast);
  EXPECT_EQ(tagged.speed, 2);
}

TEST_F(Tag, FailsWithoutAContactAndWhenTheLastReportIsTooOld) {
  node.expire("contact");
  EXPECT_EQ(node.tick(), Status::Failure);
  node.set("contact", Contact{.id = 7, .position = east_of_zero(50)});
  node.set("oldest", 20.0);
  EXPECT_EQ(node.tick(), Status::Running);
  node.expire("contact");
  EXPECT_EQ(node.tick(19), Status::Running);
  EXPECT_EQ(node.tick(2), Status::Failure);
  EXPECT_EQ(node.faults(), (std::vector<std::string>{
                               "there is no contact to go after: nobody reports one",
                               "the contact is lost: its last report is more than 20 s old"}));
}

TEST_F(Tag, KeepsTheContactAcrossARestart) {
  node.set("contact", Contact{.id = 7, .position = east_of_zero(50), .course = kEast, .speed = 2});
  EXPECT_EQ(node.tick(), Status::Running);
  node.expire("contact");
  EXPECT_EQ(node.tick(5), Status::Running);
  node.resume();
  node.expire("contact");
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_LT(metres(node.get<GeoPosition2D>("place"), east_of_zero(60)), 0.5);
}

TEST_F(Tag, DoesNotTagAfterARestartUntilItHearsOfTheContactAgain) {
  node.set("contact", Contact{.id = 7, .position = east_of_zero(5)});
  EXPECT_EQ(node.tick(), Status::Running);
  node.expire("contact");
  EXPECT_EQ(node.tick(1), Status::Running);
  node.resume();
  node.set("position", kZero);
  node.expire("contact");
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(4), Status::Running);
  node.set("contact", Contact{.id = 7, .position = east_of_zero(5)});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(4), Status::Success);
}

TEST_F(Tag, RefusesAContactThatIsNowhere) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const std::vector<std::pair<Contact, std::string>> bad{
      {{.id = 1, .position = {}}, "a contact whose 'position' is on the Earth, off the poles"},
      {{.id = 1, .position = kZero, .course = 90},
       "a contact whose 'course' is in radians, from -2 pi to 2 pi"},
      {{.id = 1, .position = kZero, .course = 0, .speed = nan},
       "a contact whose 'speed' is a real number"}};
  for (const auto& [contact, why] : bad) {
    NodeTest<TagContact> tag;
    tag.set("position", kZero);
    tag.set("contact", contact);
    EXPECT_EQ(tag.tick(), Status::Failure);
    EXPECT_EQ(tag.faults(), std::vector<std::string>{"input port 'contact' must be " + why});
  }
}

TEST(ContactReported, HoldsWhileThereIsAContact) {
  NodeTest<ContactReported> node;
  node.expire("contact");
  EXPECT_EQ(node.tick(), Status::Failure);
  node.set("contact", Contact{.id = 7, .position = kZero});
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_EQ(node.faults(), std::vector<std::string>{});
}

class Scout final : public Io {
 public:
  Scout(Ingest& ingest, const Contact* truth) : ingest_{&ingest}, truth_{truth} {}
  void send(const Commands& commands) override {
    constexpr double kEvery = 10;
    if (commands.now() >= next_ && marine::is_origin(truth_->position)) {
      ingest_->push("scout.contact", *truth_);
      next_ = commands.now() + kEvery;
    }
  }

 private:
  Ingest* ingest_;
  const Contact* truth_;
  double next_ = 0;
};

struct Chase {
  std::optional<Status> status;
  double seconds = 0;
  double truly_away = 0;
  double depth = 0;
};

Chase chase(std::int64_t seed) {
  Registry registry;
  for (const char* directory : {SIM_DIR, PLUGIN_DIR, STANDARD_DIR}) {
    EXPECT_EQ(load_plugins(directory, registry), std::vector<std::string>{});
  }
  add_composites(registry);
  Contact truth;
  registry.add(IoManifest{.name = "scout",
                          .description = "Reports the target every 10 s",
                          .telemetry = {telemetry("scout.contact", type_of<Contact>(), "", 1)},
                          .commands = {},
                          .make = [&truth](Ingest& ingest, const Settings& /*settings*/) {
                            return std::make_unique<Scout>(ingest, &truth);
                          }});
  Chase flown;
  GeoPosition2D vehicle;
  const auto see = [&](double /*now*/, const std::vector<Event>& events) {
    for (const Event& event : events) {
      if (const auto* written = std::get_if<KeyWritten>(&event)) {
        if (written->key == "detector.contact") {
          truth = from_value<Contact>(written->value->value());
        } else if (written->key == "nav.geo_position") {
          vehicle = from_value<GeoPosition2D>(written->value->value());
        } else if (written->key == "nav.depth") {
          flown.depth = from_value<double>(written->value->value());
        }
      } else if (const auto* fault = std::get_if<Fault>(&event)) {
        ADD_FAILURE() << fault->what;
      }
    }
  };
  const Record target{
      {"center", marine::to_geo(kZero, {.north = 200, .east = 0})}, {"speed", 0.5}, {"seed", seed}};
  Engine engine{registry,
                see,
                {{"scout", {}},
                 {"sim",
                  {{"geo_origin", kZero},
                   {"depth", 5.0},
                   {"min_speed", 1.0},
                   {"max_speed", 3.0},
                   {"yaw_rate", 0.1},
                   {"rise_rate", 0.15},
                   {"current", std::vector<double>{-0.1, 0.25}},
                   {"detector_range", 1e6},
                   {"target", target}}}}};
  const NodeDef wait{.type = "Retry",
                     .ports = {{"times", 1000000}},
                     .children = {{.type = "ContactReported",
                                   .ports = {{"contact", Ref{"scout.contact"}}},
                                   .children = {}}}};
  const NodeDef tag{.type = "TagContact",
                    .ports = {{"contact", Ref{"scout.contact"}}, {"place", Ref{"now"}}},
                    .children = {}};
  const NodeDef drive{.type = "Repeat",
                      .ports = {{"times", 1000000}},
                      .children = {{.type = "GlobalMoveToWaypoint",
                                    .ports = {{"target", Ref{"now"}},
                                              {"level", marine::Level{.depth = 5.0}},
                                              {"speed", 2.5}},
                                    .children = {}}}};
  auto tree = compile({.name = "chase",
                       .keys = {{"now", type_of<GeoPosition2D>()}},
                       .root = {.type = "Sequence",
                                .ports = {},
                                .children = {wait,
                                             {.type = "Parallel",
                                              .ports = {{"successes", 1}, {"failures", 1}},
                                              .children = {tag, drive}}}}},
                      registry);
  if (!tree) {
    ADD_FAILURE() << testing::PrintToString(tree.error());
    return flown;
  }
  engine.start(*std::move(tree));
  flown.status = Status::Running;
  for (int tick = 1; tick <= 6000 && flown.status == Status::Running; ++tick) {
    flown.seconds = tick * 0.1;
    flown.status = engine.tick(flown.seconds);
  }
  flown.truly_away = metres(vehicle, truth.position);
  return flown;
}

TEST(Chase, ATorpedoTagsAWanderingTargetFromAReportEveryTenSeconds) {
  constexpr double kCounts = 10;
  constexpr double kTurnedAway = 5;
  for (std::int64_t seed = 1; seed <= 20; ++seed) {
    const Chase flown = chase(seed);
    EXPECT_EQ(flown.status, Status::Success) << seed;
    EXPECT_LT(flown.seconds, 300) << seed;
    EXPECT_LT(flown.truly_away, kCounts + kTurnedAway) << seed;
    EXPECT_NEAR(flown.depth, 5, 1) << seed;
  }
}
}  // namespace
