// The behavior on its own, with a vehicle that is only numbers.
#include <gtest/gtest.h>

#include "../src/behaviors.cpp"  // NOLINT(bugprone-suspicious-include): the nodes are private to it
#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;

// docs: behavior
struct MoveToWaypointNode : testing::Test {
  // At the origin on the surface, pointing north. It can turn on the spot.
  MoveToWaypointNode() {
    node.set("position", LocalPosition2D{.north = 0, .east = 0});
    node.set("heading", 0);
    node.set("vehicle_depth", 0);
    node.set("min_speed", 0);
    node.set("turn_rate", 10);
    node.set("depth", 0);
    node.set("target", LocalPosition2D{.north = 10});
  }
  NodeTest<MoveToWaypoint<LocalPlace>> node;
};

TEST_F(MoveToWaypointNode, DrivesAtTheTargetAndSucceedsThere) {
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_GT(node.get<double>("speed_setpoint"), 0);
  EXPECT_DOUBLE_EQ(node.get<double>("heading_setpoint"), 0);

  node.set("position", LocalPosition2D{.north = 9});
  EXPECT_EQ(node.tick(), Status::Success);
}

TEST_F(MoveToWaypointNode, CommandsNothingOnceThePositionIsLost) {
  EXPECT_EQ(node.tick(), Status::Running);
  node.expire("position");
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_FALSE(node.wrote("speed_setpoint"));
}
// docs: end behavior
}  // namespace
