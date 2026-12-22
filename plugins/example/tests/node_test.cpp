// Each node of the plugin on its own. Needs Forge and GoogleTest, no Core.
#include "poseidon/node_test.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "../src/example.cpp"  // NOLINT(bugprone-suspicious-include): the nodes are private to it

namespace {
using poseidon::NodeTest;
using poseidon::Status;

// docs: first
TEST(AtLeast, SucceedsWhileTheValueIsAtLeastTheLimit) {
  NodeTest<AtLeast> node;
  node.set("value", 0.8);
  node.set("limit", 0.2);
  EXPECT_EQ(node.tick(), Status::Success);
  node.set("value", 0.1);
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_TRUE(node.faults().empty());  // it answered no, it did not break
}
// docs: end first

// docs: struct
TEST(Within, SaysHowFarInsideTheBandTheValueIs) {
  NodeTest<Within> node;
  node.set("value", 0.25);
  EXPECT_EQ(node.tick(), Status::Success);  // the default band, from 0 to 1
  EXPECT_DOUBLE_EQ(node.get<double>("margin"), 0.25);

  node.set("band", Band{.low = 10, .high = 20});
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_DOUBLE_EQ(node.get<double>("margin"), -9.75);
}
// docs: end struct

// docs: missing
TEST(AtLeast, FailsWithAFaultOnceItsValueIsGone) {
  NodeTest<AtLeast> node;
  node.set("limit", 0.2);
  node.expire("value");  // bound to a key that has no value
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(), std::vector<std::string>{
                               "input port 'value' has no value: key 'value' was never written"});
}
// docs: end missing
}  // namespace
