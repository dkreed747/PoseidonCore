#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include "marine/platform.hpp"

namespace {
using marine::GeoPosition2D;

constexpr double kTagDistance = 10;
constexpr double kTagSeconds = 3;
constexpr double kMovedBetweenReportAndRow = 3;
constexpr double kShareOfTimeInSight = 0.9;

struct Row {
  double seconds = 0;
  std::string behavior;
  std::optional<double> to_target;
};

std::vector<Row> flown_by(const std::string& robot) {
  std::ifstream track{TRACKS + robot + ".csv"};
  std::string line;
  std::getline(track, line);
  EXPECT_EQ(line,
            "time,nav.geo_position.latitude,nav.geo_position.longitude,detector.contact.id,"
            "detector.contact.position.latitude,detector.contact.position.longitude,"
            "detector.contact.course,detector.contact.speed,tree,node,behavior");
  std::vector<Row> rows;
  while (std::getline(track, line)) {
    const auto cells = line | std::views::split(',') | std::ranges::to<std::vector<std::string>>();
    if (cells.size() != 11) {
      ADD_FAILURE() << robot << ": " << line;
      break;
    }
    rows.push_back({.seconds = std::stod(cells[0]), .behavior = cells[10], .to_target = {}});
    if (!cells[1].empty() && !cells[4].empty()) {
      const auto way = marine::to_local(
          GeoPosition2D{.latitude = std::stod(cells[1]), .longitude = std::stod(cells[2])},
          GeoPosition2D{.latitude = std::stod(cells[4]), .longitude = std::stod(cells[5])});
      rows.back().to_target = std::hypot(way.north, way.east);
    }
  }
  return rows;
}

bool sees(const Row& row) { return row.to_target.has_value(); }

TEST(ScoutAndTag, AScoutFindsTheTargetAndStaysWithIt) {
  bool found = false;
  for (const char* robot : {"scout1", "scout2"}) {
    const std::vector<Row> rows = flown_by(robot);
    const auto first = std::ranges::find_if(rows, sees);
    if (first == rows.end()) {
      continue;
    }
    found = true;
    EXPECT_NE(first, rows.begin()) << robot << " had nothing to search for";
    EXPECT_GT(std::count_if(first, rows.end(), sees),
              kShareOfTimeInSight * std::distance(first, rows.end()))
        << robot << " lost the target";
  }
  EXPECT_TRUE(found);
}

TEST(ScoutAndTag, TheChaserGoesByTheScoutsReportsToWhereTheTargetIs) {
  const std::vector<Row> rows = flown_by("chaser");
  ASSERT_FALSE(rows.empty());
  EXPECT_EQ(rows.front().behavior, "LocalLoiter");
  const auto chase = std::ranges::find(rows, "GlobalMoveToWaypoint", &Row::behavior);
  const auto home = std::ranges::find(rows, "LocalMoveToWaypoint", &Row::behavior);
  ASSERT_LT(chase, home);
  ASSERT_NE(home, rows.end());
  EXPECT_TRUE(std::none_of(rows.begin(), chase + 1, sees)) << "it saw the target by itself";

  int near = 0;
  for (const Row& row : std::ranges::subrange(chase, home)) {
    if (row.seconds > home->seconds - kTagSeconds) {
      EXPECT_LT(row.to_target.value_or(INFINITY), kTagDistance + kMovedBetweenReportAndRow)
          << "at " << row.seconds << " s";
      ++near;
    }
  }
  EXPECT_GE(near, kTagSeconds);
}
}  // namespace
