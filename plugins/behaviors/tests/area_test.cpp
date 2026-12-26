#include "../src/area.cpp"  // NOLINT(bugprone-suspicious-include)

#include <gtest/gtest.h>

#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;
using poseidon::Status;

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr GeoPosition2D kHarbour{.latitude = 41.515, .longitude = -71.345};

template <class Node, class Area, class Position>
Status at(const Area& area, const Position& position) {
  NodeTest<Node> node;
  node.set("area", area);
  node.set("position", position);
  return node.tick();
}

TEST(LocalArea, TheEdgeIsOnBothSides) {
  const LocalCircle area{.center = {.north = 10, .east = -20}, .radius = 5};
  const auto inside = [&](double north, double east) {
    return at<InsideArea<LocalArea>>(area, LocalPosition2D{.north = north, .east = east});
  };
  const auto outside = [&](double north, double east) {
    return at<OutsideArea<LocalArea>>(area, LocalPosition2D{.north = north, .east = east});
  };
  EXPECT_EQ(inside(10, -20), Status::Success);
  EXPECT_EQ(outside(10, -20), Status::Failure);
  EXPECT_EQ(inside(13, -16), Status::Success);
  EXPECT_EQ(outside(13, -16), Status::Success);
  EXPECT_EQ(inside(13.1, -16), Status::Failure);
  EXPECT_EQ(outside(13.1, -16), Status::Success);
  EXPECT_EQ(outside(12.9, -16), Status::Failure);
}

TEST(GlobalArea, IsMeasuredInMetresAlsoAcrossTheDateLine) {
  for (const GeoPosition2D& center :
       {kHarbour, GeoPosition2D{.latitude = -17, .longitude = 179.9999}}) {
    const GeoCircle area{.center = center, .radius = 100};
    const auto away = [&](double north, double east) {
      return marine::to_geo(center, {.north = north, .east = east});
    };
    EXPECT_EQ(at<InsideArea<GlobalArea>>(area, away(0, 99)), Status::Success);
    EXPECT_EQ(at<OutsideArea<GlobalArea>>(area, away(0, 99)), Status::Failure);
    EXPECT_EQ(at<InsideArea<GlobalArea>>(area, away(-101, 0)), Status::Failure);
    EXPECT_EQ(at<OutsideArea<GlobalArea>>(area, away(-101, 0)), Status::Success);
  }
}

TEST(GlobalArea, IsMeasuredFromItsCenterSoThatALargeOneKeepsItsEdge) {
  const GeoPosition2D center{.latitude = 60, .longitude = 5};
  const GeoCircle area{.center = center, .radius = 10'000};
  const auto north_east = [&](double metres) {
    const double each = metres / std::numbers::sqrt2;
    return marine::to_geo(center, {.north = each, .east = each});
  };
  EXPECT_EQ(at<InsideArea<GlobalArea>>(area, north_east(9'999)), Status::Success);
  EXPECT_EQ(at<InsideArea<GlobalArea>>(area, north_east(10'001)), Status::Failure);
}

template <class Position>
struct Places {
  Position holds;
  Position nowhere;
};
template <class Node, class Position, class Area>
void fails_without_a_position(const Area& area, const Places<Position>& places) {
  NodeTest<Node> node;
  node.set("area", area);
  EXPECT_EQ(node.tick(), Status::Failure);
  node.set("position", places.holds);
  EXPECT_EQ(node.tick(), Status::Success);
  node.expire("position");
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults().size(), 2);
  node.set("position", places.nowhere);
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults().size(), 3);
}

TEST(Area, APositionNobodyReportsFailsOnBothSides) {
  const LocalCircle local{.center = {.north = 0, .east = 0}, .radius = 5};
  const LocalPosition2D nowhere{.north = kNan, .east = 0};
  fails_without_a_position<InsideArea<LocalArea>, LocalPosition2D>(
      local, {.holds = {}, .nowhere = nowhere});
  fails_without_a_position<OutsideArea<LocalArea>, LocalPosition2D>(
      local, {.holds = {.north = 6, .east = 0}, .nowhere = nowhere});
  const GeoCircle global{.center = kHarbour, .radius = 5};
  fails_without_a_position<InsideArea<GlobalArea>, GeoPosition2D>(
      global, {.holds = kHarbour, .nowhere = {}});
  fails_without_a_position<OutsideArea<GlobalArea>, GeoPosition2D>(
      global, {.holds = {.latitude = 41.6, .longitude = -71.345}, .nowhere = {}});
}

template <class Node, class Area, class Position>
void refuses(const std::vector<std::pair<Area, std::string>>& bad, const Position& position) {
  for (const auto& [area, why] : bad) {
    NodeTest<Node> node;
    node.set("area", area);
    node.set("position", position);
    EXPECT_EQ(node.tick(), Status::Failure);
    EXPECT_EQ(node.faults(),
              std::vector<std::string>{"input port 'area' must be an area whose " + why});
  }
}

TEST(Area, OneThatCannotBeMeantIsRefused) {
  const double infinity = std::numeric_limits<double>::infinity();
  const std::string radius = "'radius' is a number above zero";
  refuses<InsideArea<LocalArea>, LocalCircle>(
      {{{.center = {.north = 0, .east = 0}, .radius = 0}, radius},
       {{.center = {.north = 0, .east = 0}, .radius = -5}, radius},
       {{.center = {.north = 0, .east = 0}, .radius = infinity}, radius},
       {{.center = {.north = infinity, .east = 0}, .radius = 5}, "'center' is in real numbers"}},
      LocalPosition2D{});
  const std::string center = "'center' has a latitude and a longitude on the Earth, off the poles";
  refuses<OutsideArea<GlobalArea>, GeoCircle>(
      {{{.center = kHarbour, .radius = 0}, radius},
       {{.center = {.latitude = 90, .longitude = 0}, .radius = 5}, center},
       {{.center = {.latitude = -71.345, .longitude = 415}, .radius = 5}, center}},
      kHarbour);
}
}  // namespace
