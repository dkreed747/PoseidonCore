#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

// The tracks of the missions in demo/guide/, held against what the docs site's guide says of each.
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

// One behavior's stretch of a track, from when it started until the next one did.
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
  double north;
  double east;
  double depth;
};
// Whether the leg ended there, as near as MoveToWaypoint comes: 2 m, and 1 m in depth.
void ended_at(const Leg& leg, const Place& place) {
  EXPECT_LT(std::hypot(leg.back().north - place.north, leg.back().east - place.east), 2.5);
  EXPECT_NEAR(leg.back().depth, place.depth, 1.1);
}

// Its places are in degrees: 0.00036 of latitude are 40 m there, and 0.00024 of longitude 20 m.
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
  // It stays, but for what the current carries it while it dives.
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

TEST(Guide, TheMissionInADepthBandDivesBeforeTheCheckAndComesUpAfterIt) {
  const auto flown = legs("band");
  ASSERT_EQ(flown.size(), 3);
  EXPECT_GT(flown[0].back().depth, 2);
  ended_at(flown[1], {.north = 40, .east = 0, .depth = 5});
  ended_at(flown[2], {.north = 40, .east = 0, .depth = 0});
}

TEST(Guide, WithASmallBatteryTheGuardFailsTheMissionAndTheFallbackTreeComesHome) {
  const auto flown = legs("fault");
  ASSERT_EQ(flown.size(), 4);  // three sides of the square, the third one cut short
  EXPECT_GT(flown[2].back().north, 5);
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
  // The first tick or two of the first leg are flown before the payload has reported.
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

TEST(Guide, OneSubtreeDriftsInTwoAreasForTwoTimes) {
  const auto flown = legs("areas");
  ASSERT_EQ(names(flown),
            (Names{"LocalMoveToWaypoint", "LocalDrift", "LocalMoveToWaypoint", "LocalDrift"}));
  EXPECT_NEAR(flown[1].back().seconds - flown[1].front().seconds, 120, 0.3);
  EXPECT_NEAR(flown[3].back().seconds - flown[3].front().seconds, 60, 0.3);
  EXPECT_NEAR(flown[1].back().depth, 5, 0.1);
  EXPECT_NEAR(flown[3].back().depth, 2, 0.1);
  // Each drift goes as far as the edge of its area, coasts a little over it and is driven back.
  const auto furthest = [](const Leg& leg, const Place& center) {
    double most = 0;
    for (const Row& row : leg) {
      most = std::max(most, std::hypot(row.north - center.north, row.east - center.east));
    }
    return most;
  };
  EXPECT_NEAR(furthest(flown[1], {.north = 40, .east = 0, .depth = 5}), 8.5, 0.5);
  EXPECT_NEAR(furthest(flown[3], {.north = 0, .east = 40, .depth = 2}), 12.5, 0.5);
}

}  // namespace
