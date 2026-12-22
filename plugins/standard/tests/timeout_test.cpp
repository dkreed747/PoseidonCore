// The decorator on its own, with a child that is only a status.
#include <gtest/gtest.h>

#include "../src/standard.cpp"  // NOLINT(bugprone-suspicious-include): the nodes are private to it
#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;

// docs: decorator
TEST(Timeout, FailsWithoutTickingAChildThatTookTooLong) {
  NodeTest<Timeout> node;
  node.set("seconds", 10);
  node.children({Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(9), Status::Running);  // 9 seconds later
  EXPECT_EQ(node.tick(9), Status::Failure);
  EXPECT_EQ(node.child_ticks(0), 2);
}

TEST(Timeout, EndsAsItsChildDoes) {
  NodeTest<Timeout> node;
  node.set("seconds", 10);
  node.children({Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  node.children({Status::Success});  // from now on
  EXPECT_EQ(node.tick(), Status::Success);
}

TEST(Timeout, StartsItsClockAgainAfterAStop) {
  NodeTest<Timeout> node;
  node.set("seconds", 10);
  node.children({Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  node.stop();  // as when its parent turns to another child
  EXPECT_EQ(node.tick(60), Status::Running);
}
// docs: end decorator
}  // namespace
