#include "../src/depth_band.cpp"  // NOLINT(bugprone-suspicious-include): the node is private to it

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;
using poseidon::Status;
using uuv::DepthBand;

Status at(const DepthBand& band, double depth) {
  NodeTest<InsideDepthBand> node;
  node.set("band", band);
  node.set("depth", depth);
  return node.tick();
}

TEST(InsideDepthBand, HoldsFromOneEndToTheOther) {
  const DepthBand band{.shallowest = 5, .deepest = 20};
  EXPECT_EQ(at(band, 4.9), Status::Failure);
  EXPECT_EQ(at(band, 5), Status::Success);
  EXPECT_EQ(at(band, 20), Status::Success);
  EXPECT_EQ(at(band, 20.1), Status::Failure);
}

TEST(InsideDepthBand, AnEndLeftOutSetsNoLimit) {
  EXPECT_EQ(at({.shallowest = 5, .deepest = {}}, 6000), Status::Success);
  EXPECT_EQ(at({.shallowest = 5, .deepest = {}}, 4), Status::Failure);
  EXPECT_EQ(at({.shallowest = {}, .deepest = 20}, -0.2), Status::Success);  // on a wave
  EXPECT_EQ(at({.shallowest = {}, .deepest = 20}, 21), Status::Failure);
}

TEST(InsideDepthBand, ADepthNobodyReportsIsABreach) {
  NodeTest<InsideDepthBand> node;
  node.set("band", DepthBand{.shallowest = {}, .deepest = 20});
  EXPECT_EQ(node.tick(), Status::Failure);  // never written
  node.set("depth", 10);
  EXPECT_EQ(node.tick(), Status::Success);
  node.expire("depth");
  EXPECT_EQ(node.tick(), Status::Failure);  // too old
  EXPECT_EQ(node.faults().size(), 2);
  node.set("depth", -std::numeric_limits<double>::infinity());
  EXPECT_EQ(node.tick(), Status::Failure);
}

TEST(InsideDepthBand, ABandThatCannotBeMeantIsRefused) {
  const std::string upside_down = "a band whose shallowest depth is less than its deepest";
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double infinity = std::numeric_limits<double>::infinity();
  const std::vector<std::pair<DepthBand, std::string>> bad{
      {{.shallowest = 20, .deepest = 5}, upside_down},
      {{.shallowest = 5, .deepest = 5}, upside_down},
      {{.shallowest = -5, .deepest = 20},
       "a band whose 'shallowest' is 0 or more: depth is positive down"},
      {{.shallowest = {}, .deepest = -20},
       "a band whose 'deepest' is 0 or more: depth is positive down"},
      {{.shallowest = nan, .deepest = 20}, "a band whose 'shallowest' is a real number"},
      {{.shallowest = 5, .deepest = infinity}, "a band whose 'deepest' is a real number"},
      {{}, "a band with a shallowest or a deepest depth"},
  };
  for (const auto& [band, why] : bad) {
    NodeTest<InsideDepthBand> node;
    node.set("band", band);
    node.set("depth", 10);
    EXPECT_EQ(node.tick(), Status::Failure);
    EXPECT_EQ(node.faults(), std::vector<std::string>{"input port 'band' must be " + why});
  }
}
}  // namespace
