#include "poseidon/core/team/wire.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace example {
enum class Mood : std::uint8_t { Calm, Rough };
POSEIDON_ENUM(Mood, "example.Mood", Calm, Rough)
struct Point {
  double x = 0;
  double y = 0;
  bool operator==(const Point&) const = default;
};
POSEIDON_STRUCT(Point, "example.Point", x, y)
struct Everything {
  bool yes = false;
  std::int16_t small = 0;
  double real = 0;
  std::string text;
  poseidon::Id id;
  poseidon::Time time;
  poseidon::Duration wait{};
  std::optional<Point> maybe;
  std::optional<Point> nothing;
  std::vector<Point> points;
  Mood mood = Mood::Calm;
  bool operator==(const Everything&) const = default;
};
POSEIDON_STRUCT(Everything, "example.Everything", yes, small, real, text, id, time, wait, maybe,
                nothing, points, mood)
struct Fix {
  double angle = 0;
  std::optional<double> speed = std::nullopt;
  std::optional<std::vector<double>> levels = std::nullopt;
  double whole = 0;
};
POSEIDON_STRUCT(Fix, "example.Fix", angle, speed, levels, whole)
POSEIDON_DECIMALS(Fix, angle, 6)
POSEIDON_DECIMALS(Fix, speed, 2)
POSEIDON_DECIMALS(Fix, levels, 0)
}  // namespace example

namespace {
using namespace poseidon;
using namespace std::chrono_literals;
using example::Everything;

Everything everything() {
  return {.yes = true,
          .small = -5,
          .real = 1.0 / 3,
          .text = "two\nlines",
          .id = {.bytes = {1, 2, 3}},
          .time = Time{-3ns},
          .wait = 90s,
          .maybe = example::Point{.x = 1, .y = -2},
          .nothing = {},
          .points = {{.x = 3, .y = 4}, {.x = 5, .y = 6}},
          .mood = example::Mood::Rough};
}

TEST(Wire, EveryKindOfValueComesBackAsItWas) {
  const Type type = type_of<Everything>();
  const auto back = team::unpack(team::pack(Value{everything()}, type), type);
  EXPECT_EQ(from_value<Everything>(back.value_or(Value{Everything{}})), everything());
}

TEST(Wire, APointTakesSixteenBytes) {
  EXPECT_EQ(team::pack(Value{example::Point{.x = 1, .y = 2}}, type_of<example::Point>()).size(),
            16);
}

example::Fix sent(const example::Fix& fix) {
  const Type type = type_of<example::Fix>();
  return from_value<example::Fix>(
      team::unpack(team::pack(Value{fix}, type), type).value_or(Value{example::Fix{}}));
}
std::size_t bytes_of_angle(double angle) {
  const std::size_t others = team::pack(Value{example::Fix{}}, type_of<example::Fix>()).size() - 1;
  return team::pack(Value{example::Fix{.angle = angle}}, type_of<example::Fix>()).size() - others;
}

TEST(Wire, AFieldWithDecimalsComesBackRoundedToThem) {
  const example::Fix back = sent(
      {.angle = -71.3450004999, .speed = 1.006, .levels = {{2.5, -0.4, 1e6}}, .whole = 1.0 / 3});
  EXPECT_EQ(back.angle, -71.345);
  EXPECT_EQ(back.speed, 1.01);
  EXPECT_EQ(back.levels, (std::vector<double>{3, 0, 1e6}));
  EXPECT_EQ(back.whole, 1.0 / 3);
}

TEST(Wire, AnAngleInMillionthsTakesFourBytesOrFive) {
  EXPECT_EQ(bytes_of_angle(0), 1);
  EXPECT_EQ(bytes_of_angle(41.515123), 4);
  EXPECT_EQ(bytes_of_angle(-134.217727), 4);
  EXPECT_EQ(bytes_of_angle(134.217728), 5);
  EXPECT_EQ(bytes_of_angle(-180), 5);
}

TEST(Wire, ANumberTooLargeForItsDecimalsOrNoNumberIsSentWhole) {
  constexpr double kEndless = std::numeric_limits<double>::infinity();
  for (const double number : {9'007'199'254.740'993, -1e300, 1e308, kEndless, -kEndless}) {
    EXPECT_EQ(sent({.angle = number}).angle, number);
    EXPECT_EQ(bytes_of_angle(number), 9) << number;
  }
  EXPECT_TRUE(std::isnan(sent({.angle = std::nan("")}).angle));
  EXPECT_EQ(sent({.angle = 9'007'199'254.740'99}).angle, 9'007'199'254.740'99);
}

TEST(Wire, ANumberIsSentWholeFromTwoToThe53On) {
  const auto size = [](double level) {
    return team::pack(Value{example::Fix{.levels = {{level}}}}, type_of<example::Fix>()).size();
  };
  constexpr double kLimit = 1ULL << 53U;
  EXPECT_EQ(size(kLimit), size(kLimit - 1) + 1);
  EXPECT_EQ(sent({.levels = {{kLimit - 1, 1 - kLimit}}}).levels,
            (std::vector<double>{kLimit - 1, 1 - kLimit}));
}

TEST(Wire, AnIntTakesTheBytesItNeeds) {
  constexpr std::int64_t kLeast = std::numeric_limits<std::int64_t>::min();
  constexpr std::int64_t kMost = std::numeric_limits<std::int64_t>::max();
  for (const auto& [number, size] : std::vector<std::pair<std::int64_t, std::size_t>>{
           {0, 1},
           {63, 1},
           {-64, 1},
           {64, 2},
           {-65, 2},
           {std::numeric_limits<std::int32_t>::max(), 5},
           {std::numeric_limits<std::int32_t>::min(), 5},
           {kMost, 10},
           {kLeast, 10}}) {
    const team::Bytes bytes = team::pack(Value{number}, Type::Int);
    EXPECT_EQ(bytes.size(), size) << number;
    EXPECT_EQ(team::unpack(bytes, Type::Int), Value{number});
  }
}

TEST(Wire, AnIntOfMoreThan64BitsIsRefused) {
  team::Bytes bytes(9, std::byte{0xff});
  bytes.push_back(std::byte{1});
  EXPECT_EQ(team::unpack(bytes, Type::Int), Value{std::numeric_limits<std::int64_t>::min()});
  bytes.back() = std::byte{2};
  EXPECT_EQ(team::unpack(bytes, Type::Int), std::nullopt);
  bytes.back() = std::byte{0x81};
  bytes.push_back(std::byte{0});
  EXPECT_EQ(team::unpack(bytes, Type::Int), std::nullopt);
}

TEST(Wire, CutOrLongerBytesAreNoValue) {
  const Type type = type_of<Everything>();
  team::Bytes bytes = team::pack(Value{everything()}, type);
  for (std::size_t size = 0; size < bytes.size(); ++size) {
    EXPECT_EQ(team::unpack(std::span{bytes}.first(size), type), std::nullopt) << size;
  }
  bytes.push_back(std::byte{0});
  EXPECT_EQ(team::unpack(bytes, type), std::nullopt);
}

TEST(Wire, AValueItsTypeCannotHoldIsRefused) {
  const team::Bytes large = team::pack(Value{std::int64_t{300}}, Type::Int);
  EXPECT_NE(team::unpack(large, Type::Int), std::nullopt);
  EXPECT_EQ(team::unpack(large, type_of<std::uint8_t>()), std::nullopt);
  EXPECT_EQ(team::unpack(team::Bytes(2, std::byte{9}), type_of<example::Mood>()), std::nullopt);
}

TEST(Wire, AFlagIsNoughtOrOne) {
  for (const Type& type : {Type{Type::Bool}, Type{Type::Optional, Type::Bool}}) {
    EXPECT_NE(team::unpack(team::Bytes(1, std::byte{0}), type), std::nullopt);
    EXPECT_EQ(team::unpack(team::Bytes{std::byte{2}, std::byte{1}}, type), std::nullopt);
  }
  EXPECT_EQ(team::unpack(team::Bytes(1, std::byte{2}), Type::Bool), std::nullopt);
}

TEST(Wire, AListThatClaimsMoreThanItHoldsIsRefusedAtOnce) {
  EXPECT_EQ(team::unpack(team::Bytes(12, std::byte{0xff}), Type{Type::List, Type::Bool}),
            std::nullopt);
}

TEST(Wire, TheHashesAreTheSameInEveryBuild) {
  EXPECT_EQ(team::name_hash(""), 0x811c9dc5);
  EXPECT_EQ(team::name_hash("a"), 0xe40c292c);
  EXPECT_EQ(team::short_type_hash(type_of<example::Point>()), 46'395);
  EXPECT_EQ(team::short_type_hash(type_of<Everything>()), 54'961);
}

TEST(Wire, AnEnumWithItsSymbolsInAnotherOrderHasAnotherHash) {
  EXPECT_NE(team::short_type_hash(Type::enumeration("example.Mood", {"Calm", "Rough"})),
            team::short_type_hash(Type::enumeration("example.Mood", {"Rough", "Calm"})));
}

TEST(Wire, AFieldWithOtherDecimalsHasAnotherHash) {
  Type other = type_of<example::Fix>();
  other.fields.front().decimals = 5;
  EXPECT_NE(team::short_type_hash(other), team::short_type_hash(type_of<example::Fix>()));
}

TEST(Wire, ATypeWithAnotherFieldHasAnotherHash) {
  const Type one =
      Type::structure("example.Point", {{.name = "x", .type = Type::Float, .fallback = 0.0}});
  const Type two =
      Type::structure("example.Point", {{.name = "y", .type = Type::Float, .fallback = 0.0}});
  EXPECT_NE(team::short_type_hash(one), team::short_type_hash(two));
}
}  // namespace
