#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "poseidon/core/yaml.hpp"

namespace {
using namespace poseidon;

std::string slurp(const char* path) {
  std::ifstream file{path};
  return {std::istreambuf_iterator<char>{file}, {}};
}

// The mission's nodes by id, which is depth-first order.
void flatten(const NodeDef& node, std::vector<const NodeDef*>& nodes) {
  nodes.push_back(&node);
  for (const NodeDef& child : node.children) {
    flatten(child, nodes);
  }
}

template <class T>
T port(const NodeDef& node, const std::string& name, Type type) {
  return std::get<T>(coerce(std::get<Value>(node.ports.at(name)), type).value_or(Value{}));
}

// The track poseidon_core_flies_the_demo recorded, held against the mission that asked for it:
// every behavior must have done its job, not merely ended.
TEST(Demo, EveryBehaviorDidWhatTheMissionAsked) {
  const auto mission = from_yaml(slurp(MISSION));
  ASSERT_TRUE(mission.has_value());
  std::vector<const NodeDef*> nodes;
  flatten(mission->root, nodes);

  // Metres over the ground from the behavior's target or center, tick by tick, per node id.
  std::map<std::size_t, std::vector<double>> ranges;
  std::ifstream track{TRACK};
  std::string line;
  std::getline(track, line);
  ASSERT_EQ(line, "time,north,east,depth,node,behavior");
  while (std::getline(track, line)) {
    std::ranges::replace(line, ',', ' ');
    std::istringstream row{line};
    double time = 0;
    double north = 0;
    double east = 0;
    double depth = 0;
    std::size_t node = 0;
    ASSERT_TRUE(row >> time >> north >> east >> depth >> node) << line;
    const NodeDef& behavior = *nodes.at(node);
    const Vec point =
        port<Vec>(behavior, behavior.ports.contains("target") ? "target" : "center", Type::Vec);
    ranges[node].push_back(std::hypot(north - point.at(0), east - point.at(1)));
  }

  std::map<std::string, int, std::less<>> flown;
  for (const auto& [node, range] : ranges) {
    const NodeDef& behavior = *nodes.at(node);
    const double furthest = std::ranges::max(range);
    ++flown[behavior.type];
    if (behavior.type == "MoveToWaypoint") {
      // Its last row is the tick before it arrived within its 2 m: the next node has the row after.
      EXPECT_LT(range.back(), 2.5) << "node " << node << " ended away from its target";
    } else if (behavior.type == "Drift") {
      const auto radius = port<double>(behavior, "radius", Type::Float);
      EXPECT_GT(furthest, radius) << "the current never carried it out of the area";
      EXPECT_LT(furthest, radius + 1) << "it was not driven back when it left the area";
      EXPECT_LT(range.back(), radius);
    } else if (behavior.type == "Loiter") {
      const auto radius = port<double>(behavior, "radius", Type::Float);
      const double mean =
          std::ranges::fold_left(range, 0.0, std::plus{}) / static_cast<double>(range.size());
      EXPECT_NEAR(mean, radius, 2) << "it did not hold its circle";
      EXPECT_LT(furthest, radius + 5);
      EXPECT_GT(std::ranges::min(range), radius - 6);
    }
  }
  EXPECT_EQ(flown, (std::map<std::string, int, std::less<>>{
                       {"Drift", 1}, {"Loiter", 1}, {"MoveToWaypoint", 2}}));
}

}  // namespace
