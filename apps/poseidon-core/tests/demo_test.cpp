#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <fstream>
#include <list>
#include <map>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

#include "marine/platform.hpp"
#include "poseidon/core/yaml.hpp"

namespace {
using namespace poseidon;
using marine::LocalPosition2D;

void flatten(const NodeDef& node, std::vector<const NodeDef*>& nodes) {
  nodes.push_back(&node);
  for (const NodeDef& child : node.children) {
    flatten(child, nodes);
  }
}

// Which node of the flown trees a row of the track means: `mission 5/3` is the seventh.
using Places = std::map<std::string, std::size_t, std::less<>>;
// The trees of a `<track>.yaml`, one text each, with the nodes' places for their paths, because
// from_yaml takes no path. Puts the paths in `places`.
std::vector<std::string> flown_trees(const std::string& path, Places& places) {
  std::vector<std::string> texts{""};
  std::ifstream file{path};
  for (std::string line; std::getline(file, line); texts.back() += line + "\n") {
    if (line == "---") {
      texts.emplace_back();
      line = "";
    } else if (const auto found = line.find(" id: "); found != std::string::npos) {
      const std::string tree = texts.size() == 1 ? "mission " : "fallback ";
      places.emplace(tree + line.substr(found + 5), places.size());
      line.replace(found + 5, std::string::npos, std::to_string(places.size()));
    }
  }
  return texts;
}

template <class T>
T port(const NodeDef& node, const std::string& name, const Type& type) {
  return from_value<T>(coerce(std::get<Value>(node.ports.at(name)), type).value_or(Value{}));
}

// A recorded track held against the trees that were flown, the mission and then any fallback:
// metres over the ground from the behavior's target or center, tick by tick, per node.
struct Flight {
  explicit Flight(const std::string& track_path) {
    Places places;
    for (const std::string& text : flown_trees(track_path + ".yaml", places)) {
      trees.push_back(
          from_yaml(text, {{"marine.LocalPosition2D", type_of<LocalPosition2D>()}}).value());
      flatten(trees.back().root, nodes);
    }
    std::ifstream track{track_path};
    std::string line;
    std::getline(track, line);
    const bool dives = line.contains("nav.depth");
    EXPECT_EQ(line, std::string{"time,nav.position.north,nav.position.east,"} +
                        (dives ? "nav.depth," : "") + "payload.active,tree,node,behavior");
    while (std::getline(track, line)) {
      std::ranges::replace(line, ',', ' ');
      std::istringstream row{line};
      double north = 0;
      double east = 0;
      double depth = 0;
      row >> seconds >> north >> east;
      if (dives) {
        row >> depth;
      }
      bool payload = false;
      std::string tree;
      std::string path;
      EXPECT_TRUE(row >> payload >> tree >> path) << line;
      last = places.at(std::format("{} {}", tree, path));
      rows.push_back({.seconds = seconds, .node = last, .payload = payload});
      const NodeDef& behavior = *nodes.at(last);
      const auto point =
          port<LocalPosition2D>(behavior, behavior.ports.contains("target") ? "target" : "center",
                                type_of<LocalPosition2D>());
      ranges[last].push_back(std::hypot(north - point.north, east - point.east));
    }
  }
  std::list<TreeDef> trees;  // a list: the nodes point into them
  std::vector<const NodeDef*> nodes;
  std::map<std::size_t, std::vector<double>> ranges;
  struct Row {
    double seconds;
    std::size_t node;
    bool payload;  // it was on
  };
  std::vector<Row> rows;
  double seconds = 0;    // the time of the last row
  std::size_t last = 0;  // the node of the last row
};

// Every behavior must have done its job, not merely ended. `count` is how many of each flew.
void did_its_job(const Flight& flight, const std::map<std::string, int, std::less<>>& count) {
  const auto& [trees, nodes, ranges, rows, seconds, last] = flight;

  std::map<std::string, int, std::less<>> flown;
  for (const auto& [node, range] : ranges) {
    const NodeDef& behavior = *nodes.at(node);
    const double furthest = std::ranges::max(range);
    ++flown[behavior.type];
    if (behavior.type == "LocalMoveToWaypoint") {
      // Its last row is the tick before it arrived within its 2 m: the next node has the row after.
      EXPECT_LT(range.back(), 2.5) << "node " << node << " ended away from its target";
    } else if (behavior.type == "LocalDrift") {
      const auto radius = port<double>(behavior, "radius", Type::Float);
      EXPECT_GT(furthest, radius) << "the current never carried it out of the area";
      EXPECT_LT(furthest, radius + 1) << "it was not driven back when it left the area";
      EXPECT_LT(range.back(), radius);
    } else if (behavior.type == "LocalLoiter") {
      const auto radius = port<double>(behavior, "radius", Type::Float);
      // It starts wherever the behavior before it ended. The second half is flown on the circle.
      const auto half = static_cast<std::ptrdiff_t>(range.size() / 2);
      const auto [nearest, widest] = std::ranges::minmax(range | std::views::drop(half));
      EXPECT_NEAR(nearest, radius, 0.5) << "it did not hold its circle";
      EXPECT_NEAR(widest, radius, 0.5) << "it did not hold its circle";
    }
  }
  EXPECT_EQ(flown, count);
}

// The track poseidon_core_flies_the_demo recorded.
TEST(Demo, EveryBehaviorDidWhatTheMissionAsked) {
  did_its_job(Flight{TRACK}, {{"LocalDrift", 1}, {"LocalLoiter", 1}, {"LocalMoveToWaypoint", 2}});
}

// The track poseidon_core_flies_a_surface_vehicle recorded.
TEST(Demo, EveryBehaviorDidTheSameOnASurfaceVehicle) {
  did_its_job(Flight{SURFACE_TRACK},
              {{"LocalDrift", 1}, {"LocalLoiter", 1}, {"LocalMoveToWaypoint", 1}});
}

// The survey leg is the one flown beside a RunPayload. The payload is on from its second tick, and
// off again once the command it left has aged out.
void surveyed_its_leg(const Flight& flight) {
  bool surveying = false;
  double changed = -marine::kMaxAge;  // when the leg began or ended. Before the start: long ago
  int surveyed = 0;
  for (const auto& [seconds, node, payload] : flight.rows) {
    if (surveying != (flight.nodes.at(node - 1)->type == "RunPayload")) {
      surveying = !surveying;
      changed = seconds;
    }
    if (seconds - changed > (surveying ? 0 : marine::kMaxAge) + 0.15) {
      EXPECT_EQ(payload, surveying) << "at " << seconds << " s, in node " << node;
    }
    surveyed += static_cast<int>(surveying && payload);
  }
  EXPECT_GT(surveyed, 300);  // ticks: 50 m at 1.5 m/s
  EXPECT_FALSE(surveying) << "the leg never ended";
}

TEST(Demo, ThePayloadIsOnDuringTheSurveyLegAndOffEverywhereElse) {
  surveyed_its_leg(Flight{TRACK});
  surveyed_its_leg(Flight{SURFACE_TRACK});
}

// The track poseidon_core_flies_the_fallback recorded, with a battery too small for the mission:
// the mission was cut short, and the fallback tree's LocalMoveToWaypoint brought the vehicle home.
TEST(Demo, AFaultHandsOverToTheFallbackTreeWhichBringsTheVehicleHome) {
  const Flight flight{FAULT_TRACK};
  ASSERT_EQ(flight.last, flight.nodes.size() - 1) << "the fallback tree did not fly last";
  EXPECT_EQ(flight.nodes.at(flight.last)->type, "LocalMoveToWaypoint");
  EXPECT_LT(flight.ranges.at(flight.last).back(), 2.5) << "it did not come home";
  EXPECT_GT(flight.ranges.at(flight.last).front(), 30) << "the mission failed before it left";
  EXPECT_LT(flight.ranges.size(), 5) << "the mission was not cut short";
}

// The track poseidon_core_flies_past_a_target recorded. The target lies 30 m north and 10 m east of
// the start and is seen within 20 m. A report ages out, so the last one stays a while longer.
TEST(Demo, TheTrackHasAContactOnlyWhileItIsInSight) {
  std::ifstream track{SIGHTING_TRACK};
  std::string line;
  std::getline(track, line);
  EXPECT_EQ(line,
            "time,nav.position.north,nav.position.east,detector.contact.id,"
            "detector.contact.position.latitude,detector.contact.position.longitude,"
            "detector.contact.course,detector.contact.speed,tree,node,behavior");
  double seen = -2 * marine::kMaxAge;  // when it was last in range. Before the start: long ago
  int with = 0;
  int before = 0;
  int after = 0;
  while (std::getline(track, line)) {
    std::vector<std::string> cells;
    for (const auto cell : line | std::views::split(',')) {
      cells.emplace_back(cell.begin(), cell.end());
    }
    ASSERT_EQ(cells.size(), 11) << line;
    const double seconds = std::stod(cells[0]);
    const double range = std::hypot(std::stod(cells[1]) - 30, std::stod(cells[2]) - 10);
    if (range < 20) {
      seen = seconds;
    }
    const auto contact = cells | std::views::drop(3) | std::views::take(5);
    if (std::ranges::all_of(contact, &std::string::empty)) {
      EXPECT_GE(range, 19.5) << line;  // the report of one tick is in the next one's row
      ++(with == 0 ? before : after);
    } else {
      EXPECT_LE(seconds - seen, marine::kMaxAge + 0.15) << line;
      EXPECT_EQ(cells[3], "1");
      EXPECT_NEAR(std::stod(cells[4]), 60.00027, 1e-5);
      EXPECT_NEAR(std::stod(cells[5]), 5.00018, 1e-5);
      ++with;
    }
  }
  EXPECT_GT(before, 50);
  EXPECT_GT(with, 200);
  EXPECT_GT(after, 50);
}

}  // namespace
