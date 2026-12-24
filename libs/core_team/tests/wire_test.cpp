#include "poseidon/core/team/wire.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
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

TEST(Wire, ATypeWithAnotherFieldHasAnotherHash) {
  const Type one =
      Type::structure("example.Point", {{.name = "x", .type = Type::Float, .fallback = 0.0}});
  const Type two =
      Type::structure("example.Point", {{.name = "y", .type = Type::Float, .fallback = 0.0}});
  EXPECT_NE(team::short_type_hash(one), team::short_type_hash(two));
}
}  // namespace
