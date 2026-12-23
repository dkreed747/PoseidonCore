#include <gtest/gtest.h>

#include "../src/behaviors.cpp"  // NOLINT(bugprone-suspicious-include): the nodes are private to it
#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;

// docs: behavior
struct MoveToWaypointNode : testing::Test {
  MoveToWaypointNode() {
    node.set("position", LocalPosition2D{.north = 0, .east = 0});
    node.set("vehicle_yaw", 0);
    node.set("vehicle_depth", 0);
    node.set("spec", PlatformSpec{.type = marine::VehicleType::Underwater,
                                  .min_speed = 0,
                                  .max_speed = 2,
                                  .yaw_rate = 0.17,
                                  .max_depth = 50});
    node.set("level", Level{.depth = 0});
    node.set("target", LocalPosition2D{.north = 10});
  }
  NodeTest<MoveToWaypoint<LocalPlace>> node;
};

TEST_F(MoveToWaypointNode, DrivesAtTheTargetAndSucceedsThere) {
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_GT(node.get<double>("speed_setpoint"), 0);
  EXPECT_DOUBLE_EQ(node.get<double>("yaw_setpoint"), 0);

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

TEST_F(MoveToWaypointNode, DrivesAfterATargetThatMovesAwayWhileItTurns) {
  node.set("yaw", 3);
  for (int move = 0; move < 3; ++move) {
    node.set("target", LocalPosition2D{.north = 0.5});
    EXPECT_EQ(node.tick(), Status::Running);
    EXPECT_DOUBLE_EQ(node.get<double>("yaw_setpoint"), 3);
    EXPECT_DOUBLE_EQ(node.get<double>("speed_setpoint"), 0);
    node.set("target", LocalPosition2D{.north = 20});
    EXPECT_EQ(node.tick(), Status::Running);
    EXPECT_DOUBLE_EQ(node.get<double>("yaw_setpoint"), 0);
    EXPECT_GT(node.get<double>("speed_setpoint"), 0);
  }
}

TEST_F(MoveToWaypointNode, AnAltitudeBecomesADepthThatFollowsTheSeabed) {
  node.set("level", Level{.altitude = 5});
  node.set("vehicle_depth", 10);
  node.set("vehicle_altitude", 12);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_DOUBLE_EQ(node.get<double>("depth_setpoint"), 17);
  node.set("vehicle_altitude", 3);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_DOUBLE_EQ(node.get<double>("depth_setpoint"), 8);
}

TEST_F(MoveToWaypointNode, AnAltitudeIsReachedOnlyThere) {
  node.set("level", Level{.altitude = 5});
  node.set("target", LocalPosition2D{});
  node.set("vehicle_depth", 10);
  node.set("vehicle_altitude", 7);
  EXPECT_EQ(node.tick(), Status::Running);
  node.set("vehicle_depth", 11.5);
  node.set("vehicle_altitude", 5.5);
  EXPECT_EQ(node.tick(), Status::Success);
}

TEST_F(MoveToWaypointNode, AnAltitudeAboveTheSurfaceIsTheSurface) {
  node.set("level", Level{.altitude = 20});
  node.set("vehicle_depth", 4);
  node.set("vehicle_altitude", 8);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_DOUBLE_EQ(node.get<double>("depth_setpoint"), 0);
  node.set("target", LocalPosition2D{});
  node.set("vehicle_depth", 0);
  node.set("vehicle_altitude", 12);
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_EQ(node.faults(),
            std::vector<std::string>{"the water is shallower than an altitude of 20 m: the vehicle "
                                     "drives at the surface"});
}

TEST_F(MoveToWaypointNode, AnAltitudeFailsOnceTheSeabedIsOutOfRange) {
  node.set("level", Level{.altitude = 5});
  node.set("vehicle_altitude", 12);
  EXPECT_EQ(node.tick(), Status::Running);
  node.expire("vehicle_altitude");
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_FALSE(node.wrote("depth_setpoint") || node.wrote("speed_setpoint"));
  EXPECT_EQ(node.faults(),
            std::vector<std::string>{"an altitude needs 'nav.altitude', which has no value: the "
                                     "seabed is out of the sensor's range, or this platform does "
                                     "not measure it"});
}

TEST_F(MoveToWaypointNode, AnAltitudeFailsWhereTheSeabedIsTooDeepToFollow) {
  node.set("level", Level{.altitude = 5});
  node.set("vehicle_depth", 40);
  node.set("vehicle_altitude", 20);
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_FALSE(node.wrote("depth_setpoint"));
  EXPECT_EQ(node.faults(),
            std::vector<std::string>{"an altitude of 5 m is too low here: the seabed is 60.0 m "
                                     "deep, and this vehicle goes to 50 m at most"});
}

TEST_F(MoveToWaypointNode, AnAltitudeAtTheDeepestOrAtTheSurfaceIsNotFailedByRounding) {
  node.set("spec", PlatformSpec{.type = marine::VehicleType::Underwater,
                                .min_speed = 0,
                                .max_speed = 2,
                                .yaw_rate = 0.17,
                                .max_depth = 30.2});
  node.set("level", Level{.altitude = 5});
  node.set("vehicle_altitude", 35.2);
  EXPECT_EQ(node.tick(), Status::Running);
  node.set("level", Level{.altitude = 0.3});
  node.set("vehicle_depth", 0.1);
  node.set("vehicle_altitude", 0.2 - 1e-12);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.faults(), std::vector<std::string>{});
}

TEST_F(MoveToWaypointNode, AnAltitudeThatIsNoNumberFailsAndDoesNotSurface) {
  node.set("level", Level{.altitude = 5});
  node.set("vehicle_altitude", std::numeric_limits<double>::quiet_NaN());
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_FALSE(node.wrote("depth_setpoint"));
}

TEST_F(MoveToWaypointNode, ALevelIsOneOfTheTwo) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_EQ(one_of_the_two(Value{Level{}}), "a 'depth' or an 'altitude'");
  EXPECT_EQ(one_of_the_two(Value{Level{.depth = 5, .altitude = 5}}),
            "a 'depth' or an 'altitude', not both: take one away with ~, as in { altitude: 5, "
            "depth: ~ }");
  EXPECT_EQ(one_of_the_two(Value{Level{.depth = -1}}), "a 'depth' of 0 or more");
  EXPECT_EQ(one_of_the_two(Value{Level{.altitude = 0}}), "an 'altitude' above 0");
  EXPECT_NE(one_of_the_two(Value{Level{.altitude = nan}}), "");
  EXPECT_EQ(one_of_the_two(Value{Level{.depth = 0}}), "");
  EXPECT_EQ(one_of_the_two(Value{Level{.altitude = 5}}), "");
}

TEST_F(MoveToWaypointNode, AYawInDegreesIsRefusedAndNotMisread) {
  EXPECT_EQ(direction(Value{90.0}), "in radians, from -2 pi to 2 pi");
  EXPECT_NE(direction(Value{std::numeric_limits<double>::quiet_NaN()}), "");
  EXPECT_EQ(direction(Value{-3.14}), "");
}

TEST_F(MoveToWaypointNode, ASpecThatNoVehicleHasFailsItBeforeASetpoint) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const PlatformSpec good{.type = marine::VehicleType::Underwater,
                          .min_speed = 1,
                          .max_speed = 2,
                          .yaw_rate = 0.17,
                          .max_depth = 50};
  const auto with = [&good](double PlatformSpec::* field, double value) {
    PlatformSpec spec = good;
    spec.*field = value;
    return spec;
  };
  PlatformSpec above_water = good;
  above_water.max_depth = -1;
  PlatformSpec endless = with(&PlatformSpec::min_speed, std::numeric_limits<double>::infinity());
  endless.max_speed = endless.min_speed;
  PlatformSpec no_depth = good;
  no_depth.max_depth = std::nullopt;
  PlatformSpec no_type = good;
  no_type.type = marine::VehicleType::Unknown;
  for (const PlatformSpec& bad :
       {PlatformSpec{}, with(&PlatformSpec::min_speed, -1), with(&PlatformSpec::min_speed, 3),
        with(&PlatformSpec::max_speed, nan), with(&PlatformSpec::yaw_rate, 0),
        with(&PlatformSpec::yaw_rate, nan), with(&PlatformSpec::yaw_rate, 20),
        with(&PlatformSpec::max_speed, 0), endless, above_water, no_depth, no_type}) {
    EXPECT_NE(capable(Value{bad}), "");
  }
  EXPECT_EQ(capable(Value{good}), "");
  node.set("level", Level{.depth = 5});
  node.set("spec", no_depth);
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(),
            std::vector<std::string>{
                "input port 'spec' must be a vehicle that dives: its 'max_depth' is left out"});
  EXPECT_FALSE(node.wrote("speed_setpoint"));
}
}  // namespace
