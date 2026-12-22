#include "../src/battery.cpp"  // NOLINT(bugprone-suspicious-include): the node is private to it

#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;
using poseidon::Status;

TEST(BatteryAboveReserve, HoldsUntilTheReserveIsReached) {
  NodeTest<BatteryAboveReserve> node;
  node.set("reserve", 0.3);
  node.set("battery", 0.31);
  EXPECT_EQ(node.tick(), Status::Success);
  node.set("battery", 0.3);
  EXPECT_EQ(node.tick(), Status::Failure);
}

TEST(BatteryAboveReserve, ABatteryNobodyReportsIsABreach) {
  NodeTest<BatteryAboveReserve> node;
  node.set("reserve", 0.0);
  EXPECT_EQ(node.tick(), Status::Failure);  // never written
  node.set("battery", 1.0);
  EXPECT_EQ(node.tick(), Status::Success);
  node.expire("battery");
  EXPECT_EQ(node.tick(), Status::Failure);  // too old
  EXPECT_EQ(node.faults().size(), 2);
}

TEST(BatteryAboveReserve, ABatteryInPercentIsABreach) {
  NodeTest<BatteryAboveReserve> node;
  node.set("reserve", 0.3);
  node.set("battery", 57.0);
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(), std::vector<std::string>{"input port 'battery' must be from 0 to 1"});
}

TEST(BatteryAboveReserve, TheReserveIsGivenAndIsAShare) {
  NodeTest<BatteryAboveReserve> node;
  node.set("battery", 1.0);
  EXPECT_THROW(node.tick(), std::logic_error);  // as the Core refuses the mission
  for (const double bad : {-0.1, 30.0, std::numeric_limits<double>::quiet_NaN()}) {
    NodeTest<BatteryAboveReserve> refused;
    refused.set("battery", 1.0);
    refused.set("reserve", bad);
    EXPECT_EQ(refused.tick(), Status::Failure);
    EXPECT_EQ(refused.faults(),
              std::vector<std::string>{"input port 'reserve' must be from 0 to 1"});
  }
}
}  // namespace
