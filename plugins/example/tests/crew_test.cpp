#include "../src/crew.cpp"  // NOLINT(bugprone-suspicious-include)

#include <gtest/gtest.h>

#include <vector>

#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;
using poseidon::Status;
using poseidon::team::Path;

TEST(CrewInReach, CountsTheRobotsThatHaveAPath) {
  NodeTest<CrewInReach> node;
  node.set("robots", 2);
  node.set("peers", std::vector<Peer>{});
  EXPECT_EQ(node.tick(), Status::Failure);

  Peer near;
  near.path = Path{.latency_s = 0.2};
  Peer far;
  far.silent_s = 60;
  far.path = Path{.latency_s = 7};
  node.set("peers", std::vector{near, far});
  EXPECT_EQ(node.tick(), Status::Success);

  far.path.reset();
  node.set("peers", std::vector{near, far});
  EXPECT_EQ(node.tick(), Status::Failure);
}
}  // namespace
