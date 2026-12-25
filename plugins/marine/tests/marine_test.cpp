#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "marine/platform.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/team/frame.hpp"
#include "poseidon/core/team/roster.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace marine;

TEST(Domain, ASurfacePlatformHasNoKeyTwiceAndNoDepth) {
  poseidon::Registry registry;
  registry.add(poseidon::IoManifest{
      .name = "whole",
      .description = "",
      .telemetry = platform().telemetry,
      .commands = platform().commands,
      .make = [](poseidon::Ingest& /*ingest*/, const poseidon::Settings& /*settings*/) {
        return std::make_unique<poseidon::Io>();
      }});
  EXPECT_NO_THROW(poseidon::Engine{registry});
  for (const auto& [key, type] : poseidon::world_keys(registry)) {
    EXPECT_FALSE(key.contains("depth")) << key;
  }
}

TEST(Domain, AnIoForTwoServicesAddsThem) {
  const Keys both = nav() + payload();
  EXPECT_EQ(both.telemetry.size(), nav().telemetry.size() + 1);
  EXPECT_EQ(both.commands.size(), 1);
}

TEST(Wrapped, IsTheSameDirectionInOneTurn) {
  constexpr double kTurn = 2 * std::numbers::pi;
  EXPECT_DOUBLE_EQ(wrapped(-kTurn / 4), 3 * kTurn / 4);
  EXPECT_DOUBLE_EQ(wrapped((2 * kTurn) + 1), 1);
  EXPECT_EQ(wrapped(0), 0);
  EXPECT_EQ(wrapped(kTurn), 0);
}

TEST(Wrapped, StaysBelowOneTurnAndAboveZeroWhereADoubleRounds) {
  const double seventeen_turns = 6120 * std::numbers::pi / 180;
  EXPECT_EQ(wrapped(-1e-20), 0);
  EXPECT_EQ(wrapped(seventeen_turns), 0);
}

TEST(Wrapped, LeavesNoNumberAsNoNumber) { EXPECT_TRUE(std::isnan(wrapped(std::nan("")))); }

TEST(ShortestTurn, GoesAcrossNorth) {
  EXPECT_NEAR(shortest_turn(6, 0.5), (2 * std::numbers::pi) - 5.5, 1e-12);
  EXPECT_NEAR(shortest_turn(0.5, 6), 5.5 - (2 * std::numbers::pi), 1e-12);
}

TEST(IsYaw, IsAtMostOneTurnEitherWay) {
  EXPECT_TRUE(is_yaw(-6.28) && is_yaw(0) && is_yaw(6.28));
  EXPECT_FALSE(is_yaw(90) || is_yaw(-7) || is_yaw(std::nan("")));
}

// The lengths of a degree on the WGS 84 ellipsoid, from its published tables.
TEST(ToGeo, ADegreeIsAsLongAsOnTheEllipsoid) {
  const GeoPosition2D equator =
      to_geo({.latitude = 0, .longitude = 0}, {.north = 110574.3, .east = 111319.5});
  EXPECT_NEAR(equator.latitude, 1, 1e-5);
  EXPECT_NEAR(equator.longitude, 1, 1e-5);
  const GeoPosition2D south =
      to_geo({.latitude = -45, .longitude = 10}, {.north = -111131.8, .east = -78846.8});
  EXPECT_NEAR(south.latitude, -46, 1e-5);
  EXPECT_NEAR(south.longitude, 9, 1e-5);
}

TEST(ToGeo, LongitudeGoesOnAcrossTheDateLine) {
  const GeoPosition2D place =
      to_geo({.latitude = 0, .longitude = 179.5}, {.north = 0, .east = 111319.5});
  EXPECT_NEAR(place.longitude, -179.5, 1e-5);
}

TEST(ToLocal, IsTheWayBackFromToGeo) {
  const GeoPosition2D origin{.latitude = -45, .longitude = 179.99};
  const LocalPosition2D local{.north = -3000, .east = 4000};  // across the date line
  const LocalPosition2D back = to_local(origin, to_geo(origin, local));
  EXPECT_NEAR(back.north, local.north, 1e-6);
  EXPECT_NEAR(back.east, local.east, 1e-6);
}

// As a behavior does it, which knows where it is in both frames and not the origin of its own.
TEST(ToLocal, FromWhereTheVehicleIsAReportedPlaceIsInTheVehiclesFrame) {
  const GeoPosition2D origin{.latitude = 60, .longitude = 5};
  const LocalPosition2D here{.north = 3000, .east = 4000};
  const LocalPosition2D there{.north = 3600, .east = 4800};
  const LocalPosition2D way = to_local(to_geo(origin, here), to_geo(origin, there));
  EXPECT_NEAR(here.north + way.north, there.north, 1);
  EXPECT_NEAR(here.east + way.east, there.east, 1);
}

struct Robot {
  explicit Robot(std::uint8_t number)
      : roster{registry(),
               {.number = number,
                .id = {.bytes = {number}},
                .name = "auv" + std::to_string(number),
                .operators = {}},
               [](const std::string& /*line*/) {}} {}
  static poseidon::Registry registry() {
    poseidon::Registry registry;
    registry.add(poseidon::IoManifest{
        .name = "whole",
        .description = "",
        .telemetry = (platform() + detector()).telemetry,
        .commands = {},
        .make = [](poseidon::Ingest& /*ingest*/, const poseidon::Settings& /*settings*/) {
          return std::make_unique<poseidon::Io>();
        }});
    return registry;
  }
  void hear(Robot& other, double now, std::size_t room) {
    const poseidon::team::Bytes frame = encode(poseidon::team::Frame{
        .sender = 1,
        .items =
            other.roster.next_items(now, {0}, room).value_or(std::vector<poseidon::team::Item>{})});
    ASSERT_LE(frame.size(), room);
    roster.hear(poseidon::team::decode(frame).value_or(poseidon::team::Frame{}), now);
  }
  poseidon::team::Roster roster;
};

TEST(Contact, CrossesASoundLinkWithFramesOfThirtyTwoBytes) {
  Robot scout{1};
  Robot chaser{2};
  scout.roster.set_role("scout");
  chaser.hear(scout, 0, 1400);
  const Contact seen{.id = std::numeric_limits<std::int32_t>::min(),
                     .position = {.latitude = -89.12345649, .longitude = -179.98765449},
                     .course = 6.28349,
                     .speed = 81.904};
  scout.roster.tell("nav.geo_position", GeoPosition2D{.latitude = 41.515, .longitude = -71.345},
                    10);
  scout.roster.tell("detector.contact", seen, 10);
  for (int turn = 1; turn <= 8; ++turn) {
    chaser.hear(scout, 10 + turn, poseidon::team::kLeastFrame);
  }
  const auto read = chaser.roster.last_of({.role = "scout", .key = "detector.contact"});
  ASSERT_EQ(read.size(), 1);
  EXPECT_EQ(read.front().value->as<Contact>(),
            (Contact{.id = seen.id,
                     .position = {.latitude = -89.123456, .longitude = -179.987654},
                     .course = 6.283,
                     .speed = 81.9}));
  EXPECT_EQ(chaser.roster.last_of({.role = "scout", .key = "nav.geo_position"}).size(), 1);
}

TEST(ToGeo, AnOriginIsAPlaceWithAnEast) {
  EXPECT_TRUE(is_origin({.latitude = -89.9, .longitude = 180}));
  EXPECT_FALSE(is_origin({.latitude = 90, .longitude = 0}));
  EXPECT_FALSE(is_origin({.latitude = 0, .longitude = -180.1}));
  EXPECT_FALSE(is_origin({.latitude = std::nan(""), .longitude = 0}));
}

}  // namespace
