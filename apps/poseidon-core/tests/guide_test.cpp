#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace {
using Names = std::vector<std::string>;

struct Row {
  double seconds = 0;
  double north = 0;
  double east = 0;
  double depth = 0;
  bool payload = false;
  std::string tree;
  std::string node;
  std::string behavior;
};

using Leg = std::vector<Row>;

std::vector<Leg> legs(const std::string& mission) {
  std::ifstream track{TRACKS + mission + ".csv"};
  std::string line;
  std::getline(track, line);
  EXPECT_EQ(
      line,
      "time,nav.position.north,nav.position.east,nav.depth,payload.active,tree,node,behavior");
  std::vector<Leg> all;
  while (std::getline(track, line)) {
    std::ranges::replace(line, ',', ' ');
    std::istringstream cells{line};
    Row row;
    EXPECT_TRUE(cells >> row.seconds >> row.north >> row.east >> row.depth >> row.payload >>
                row.tree >> row.node >> row.behavior)
        << line;
    if (all.empty() || all.back().back().node != row.node) {
      all.emplace_back();
    }
    all.back().push_back(row);
  }
  return all;
}

Names names(const std::vector<Leg>& flown) {
  Names all;
  std::ranges::transform(flown, std::back_inserter(all),
                         [](const Leg& leg) { return leg.front().behavior; });
  return all;
}

struct Place {
  double north = 0;
  double east = 0;
  double depth = 0;
};
void ended_at(const Leg& leg, const Place& place) {
  EXPECT_LT(std::hypot(leg.back().north - place.north, leg.back().east - place.east), 2.5);
  EXPECT_NEAR(leg.back().depth, place.depth, 1.1);
}

double furthest(const Leg& leg, const Place& center) {
  double most = 0;
  for (const Row& row : leg) {
    most = std::max(most, std::hypot(row.north - center.north, row.east - center.east));
  }
  return most;
}

TEST(Guide, TheFirstMissionDrivesToBothPlaces) {
  const auto flown = legs("first");
  ASSERT_EQ(names(flown), (Names{"GlobalMoveToWaypoint", "GlobalMoveToWaypoint"}));
  ended_at(flown[0], {.north = 40, .east = 20, .depth = 3});
  ended_at(flown[1], {.north = 0, .east = 40, .depth = 3});
}

TEST(Guide, ATargetOnTheVehiclesOwnPositionOnlyDives) {
  const auto flown = legs("keys");
  ASSERT_EQ(names(flown),
            (Names{"LocalMoveToWaypoint", "LocalMoveToWaypoint", "LocalMoveToWaypoint"}));
  ended_at(flown[0], {.north = 30, .east = 0, .depth = 0});
  ended_at(flown[1], {.north = flown[0].back().north, .east = flown[0].back().east, .depth = 5});
  ended_at(flown[2], {.north = 30, .east = 30, .depth = 5});
}

TEST(Guide, TheGuardedMissionDrivesItsSquareOnce) {
  const auto flown = legs("guard");
  ASSERT_EQ(flown.size(), 4);
  ended_at(flown[0], {.north = 40, .east = 0, .depth = 3});
  ended_at(flown[1], {.north = 40, .east = 40, .depth = 3});
  ended_at(flown[2], {.north = 0, .east = 40, .depth = 3});
  ended_at(flown[3], {.north = 0, .east = 0, .depth = 0});
}

TEST(Guide, TheMissionThatTurnsForHomeDrivesItsSquareWithAFullBattery) {
  const auto flown = legs("home");
  ASSERT_EQ(flown.size(), 4);
  ended_at(flown[2], {.north = 0, .east = 40, .depth = 3});
  ended_at(flown[3], {.north = 0, .east = 0, .depth = 0});
}

TEST(Guide, WithASmallBatteryItTurnsForHomeByItsOwnTree) {
  const auto flown = legs("low");
  ASSERT_EQ(flown.size(), 4);
  EXPECT_GT(flown[2].back().north, 5);
  ended_at(flown[3], {.north = 0, .east = 0, .depth = 0});
  EXPECT_EQ(flown[3].back().tree, "mission");
}

TEST(Guide, ATakeoverEndsTheSquareAndTheWayHomeAlike) {
  const auto early = legs("takeover_20");
  ASSERT_EQ(early.size(), 1);
  EXPECT_NEAR(early[0].back().seconds, 20, 0.3);
  const auto late = legs("takeover_90");
  ASSERT_EQ(late.size(), 4);
  EXPECT_NEAR(late[3].back().seconds, 90, 0.3);
  EXPECT_GT(late[3].back().north, 5);
}

TEST(Guide, TheMissionInADepthBandDivesBeforeTheCheckAndComesUpAfterIt) {
  const auto flown = legs("band");
  ASSERT_EQ(flown.size(), 3);
  EXPECT_GT(flown[0].back().depth, 2);
  ended_at(flown[1], {.north = 40, .east = 0, .depth = 5});
  ended_at(flown[2], {.north = 40, .east = 0, .depth = 0});
}

TEST(Guide, TheVehicleTurnsRoundAtTheFenceAndGoesOnWithTheNextLeg) {
  const auto flown = legs("fence");
  ASSERT_EQ(flown.size(), 4);
  EXPECT_NEAR(furthest(flown[0], {}), 40, 0.3);
  EXPECT_LT(furthest(flown[1], {}), 50);
  ended_at(flown[1], {.north = 0, .east = 0, .depth = 3});
  ended_at(flown[2], {.north = 0, .east = 30, .depth = 3});
  ended_at(flown[3], {.north = 0, .east = 0, .depth = 0});
}

TEST(Guide, AnotherAreaGivenOnceReachesBothLegs) {
  const auto flown = legs("narrow");
  ASSERT_EQ(flown.size(), 5);
  EXPECT_NEAR(furthest(flown[0], {}), 20, 0.3);
  ended_at(flown[1], {.north = 0, .east = 0, .depth = 3});
  EXPECT_NEAR(furthest(flown[2], {}), 20, 0.3);
  ended_at(flown[4], {.north = 0, .east = 0, .depth = 0});
}

TEST(Guide, AVehicleTooSlowForTheTimeLimitComesHomeByTheFallbackTree) {
  const auto flown = legs("slow");
  ASSERT_EQ(flown.size(), 4);
  EXPECT_NEAR(flown[2].back().seconds, 180, 0.3);
  EXPECT_EQ(flown[2].back().tree, "mission");
  EXPECT_GT(flown[2].back().north, 5);
  EXPECT_EQ(flown[3].back().tree, "fallback");
  ended_at(flown[3], {.north = 0, .east = 0, .depth = 0});
}

TEST(Guide, TheMissionThatWantsNoFallbackTreeEndsWhereItFails) {
  const auto flown = legs("alone");
  ASSERT_EQ(names(flown), (Names{"LocalMoveToWaypoint"}));
  EXPECT_EQ(flown[0].front().tree, "mission");
  EXPECT_GT(flown[0].back().north, 60);
  EXPECT_LT(flown[0].back().north, 190);
}

TEST(Guide, TheFallbackGivesUpOnTheFarPointAfterItsTimeAndTakesTheNearOne) {
  const auto flown = legs("try");
  ASSERT_EQ(flown.size(), 2);
  EXPECT_NEAR(flown[0].back().seconds, 40, 0.3);
  EXPECT_LT(flown[0].back().north, 100);
  ended_at(flown[1], {.north = 20, .east = 20, .depth = 3});
}

TEST(Guide, ThePayloadIsOnAlongBothLegsAndNotBefore) {
  const auto flown = legs("survey");
  ASSERT_EQ(names(flown),
            (Names{"LocalMoveToWaypoint", "LocalMoveToWaypoint", "LocalMoveToWaypoint"}));
  EXPECT_TRUE(std::ranges::none_of(flown[0], &Row::payload));
  EXPECT_GE(std::ranges::count(flown[1], true, &Row::payload), std::ssize(flown[1]) - 2);
  EXPECT_TRUE(std::ranges::all_of(flown[2], &Row::payload));
  ended_at(flown[1], {.north = 10, .east = 50, .depth = 3});
  ended_at(flown[2], {.north = 40, .east = 50, .depth = 3});
}

TEST(Guide, TheWatchedLegsAreFlownOnceWithThePayloadOn) {
  const auto flown = legs("watch");
  ASSERT_EQ(names(flown), (Names{"LocalMoveToWaypoint", "LocalMoveToWaypoint"}));
  EXPECT_TRUE(std::ranges::all_of(flown[1], &Row::payload));
  ended_at(flown[0], {.north = 0, .east = 40, .depth = 3});
  ended_at(flown[1], {.north = 40, .east = 40, .depth = 3});
}

TEST(Guide, ThePatrolDriftsOnItsFirstLapOnly) {
  const auto flown = legs("patrol");
  ASSERT_EQ(names(flown), (Names{"LocalMoveToWaypoint", "LocalDrift", "LocalMoveToWaypoint",
                                 "LocalMoveToWaypoint", "LocalMoveToWaypoint"}));
  EXPECT_NEAR(flown[1].back().seconds - flown[1].front().seconds, 60, 0.3);
  ended_at(flown[3], {.north = 30, .east = 0, .depth = 3});
  ended_at(flown[4], {.north = 0, .east = 0, .depth = 3});
}

TEST(Guide, TheCircleEndsWithTheBatteryAndNotByItself) {
  const auto flown = legs("until");
  ASSERT_EQ(names(flown), (Names{"LocalLoiter"}));
  EXPECT_GT(flown[0].back().seconds, 300);
}

TEST(Guide, AtAnAltitudeTheDepthIsWhatIsLeftAboveTheSeabed) {
  const auto flown = legs("altitude");
  ASSERT_EQ(names(flown), (Names{"LocalMoveToWaypoint", "LocalLoiter"}));
  ended_at(flown[0], {.north = 40, .east = 0, .depth = 10});
  EXPECT_NEAR(flown[1].back().seconds - flown[1].front().seconds, 60, 0.3);
  EXPECT_NEAR(flown[1].back().depth, 25, 0.1);
}

TEST(Guide, OneSubtreeDriftsInTwoAreasForTwoTimes) {
  const auto flown = legs("areas");
  ASSERT_EQ(names(flown),
            (Names{"LocalMoveToWaypoint", "LocalDrift", "LocalMoveToWaypoint", "LocalDrift"}));
  EXPECT_NEAR(flown[1].back().seconds - flown[1].front().seconds, 120, 0.3);
  EXPECT_NEAR(flown[3].back().seconds - flown[3].front().seconds, 60, 0.3);
  EXPECT_NEAR(flown[1].back().depth, 5, 0.1);
  EXPECT_NEAR(flown[3].back().depth, 2, 0.1);
  EXPECT_NEAR(furthest(flown[1], {.north = 40, .east = 0, .depth = 5}), 8.5, 0.5);
  EXPECT_NEAR(furthest(flown[3], {.north = 0, .east = 40, .depth = 2}), 12.5, 0.5);
}

}  // namespace
