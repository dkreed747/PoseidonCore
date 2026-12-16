#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "poseidon/registry.hpp"

// What a plugin author writes: plain types, and one line each.
namespace nav {
struct Point {
  double north = 0;
  double east = 0;
  double depth = 0;
  bool operator==(const Point&) const = default;
};
POSEIDON_STRUCT(Point, "nav.Point", north, east, depth)

enum class Gait : std::uint8_t { Transit, Survey, Hover };  // Hover is left out below
POSEIDON_ENUM(Gait, "nav.Gait", Transit, Survey)

struct Waypoint {
  Point at;
  float radius = 0;
  Gait gait = Gait::Transit;
  std::optional<int> lap;
  std::vector<std::string> notes;
  bool operator==(const Waypoint&) const = default;
};
POSEIDON_STRUCT(Waypoint, "nav.Waypoint", at, radius, gait, lap, notes)
}  // namespace nav

namespace {
using namespace poseidon;
using nav::Gait;
using nav::Point;
using nav::Waypoint;

const Waypoint kHome{.at = {.north = 1, .east = 2, .depth = 3},
                     .radius = 5,
                     .gait = Gait::Survey,
                     .lap = std::nullopt,
                     .notes = {"dock"}};

TEST(Type, IsDerivedFromThePlainTypeAndNamed) {
  const Type point = type_of<Point>();
  EXPECT_EQ(point, (Type{Type::Struct,
                         {Type::Float, Type::Float, Type::Float},
                         "nav.Point",
                         {"north", "east", "depth"}}));
  const Type waypoint = type_of<Waypoint>();
  EXPECT_EQ(waypoint.names, (std::vector<std::string>{"at", "radius", "gait", "lap", "notes"}));
  EXPECT_EQ(waypoint.args.at(0), point);
  EXPECT_EQ(waypoint.args.at(2), (Type{Type::Enum, {}, "nav.Gait", {"Transit", "Survey"}}));
  EXPECT_EQ(type_name(waypoint), "nav.Waypoint");
  EXPECT_EQ(type_name(waypoint.args.at(3)), "optional<int>");
  EXPECT_EQ(type_name(type_of<std::vector<std::vector<Time>>>()), "list<list<time>>");
  EXPECT_EQ(malformed(waypoint), "");
}

TEST(Type, NamesReadBackAndBadNamesDoNot) {
  for (const Type& type :
       {Type{Type::Bool}, Type{Type::Int}, Type{Type::Float}, Type{Type::String}, Type{Type::Id},
        Type{Type::Time}, Type{Type::Duration}, type_of<std::optional<double>>(),
        type_of<std::vector<std::optional<Id>>>()}) {
    EXPECT_EQ(type_from_name(type_name(type)), type) << type_name(type);
  }
  EXPECT_EQ(type_from_name("vec"), type_of<Vec>());
  for (const char* bad : {"heading", "list", "list<>", "list<float", "float<int>", "nav.Point",
                          "optional<optional<int>>", "list<int>>", ""}) {
    EXPECT_FALSE(type_from_name(bad)) << bad;
  }
}

TEST(Type, AMalformedOneSaysWhy) {
  EXPECT_NE(malformed(Type::List), "");
  EXPECT_NE(malformed({Type::Float, {}, "nav.Float"}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "Gait", {"Walk"}}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "nav.", {"Walk"}}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "nav.Gait", {"Walk", "Walk"}}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "nav.Gait", {}}), "");
  EXPECT_NE(malformed({Type::Struct, {Type::Float}, "nav.Point", {"north", "east"}}), "");
  EXPECT_NE(malformed({Type::Struct, {Type::Float}, "nav.Point", {""}}), "");
  EXPECT_NE(malformed({Type::List, {{Type::Optional, {Type::List}}}}), "");
}

TEST(Value, APlainValueGoesInAndComesBackTheSame) {
  const Value value = kHome;
  EXPECT_EQ(from_value<Waypoint>(value), kHome);
  // The value explains itself: fields by name, an enum by its symbol, no lap as nothing.
  const auto& record = std::get<Record>(value);
  EXPECT_EQ(record.at(0).name, "at");
  EXPECT_EQ(record.at(0).value, (Value{Record{{"north", 1.0}, {"east", 2.0}, {"depth", 3.0}}}));
  EXPECT_EQ(record.at(2).value, Value{std::string{"Survey"}});
  EXPECT_EQ(record.at(3).value, Value{});
  // It is already in its type's form.
  EXPECT_EQ(coerce(value, type_of<Waypoint>()), value);

  const Time now = std::chrono::time_point_cast<Duration>(std::chrono::system_clock::now());
  EXPECT_EQ(from_value<Time>(Value{now}), now);
  EXPECT_EQ(from_value<Duration>(Value{Duration{5}}), Duration{5});
  EXPECT_EQ(from_value<Id>(Value{Id{{1, 2, 3}}}), (Id{{1, 2, 3}}));
  EXPECT_EQ(from_value<Vec>(Value{Vec{1, 2}}), (Vec{1, 2}));
  EXPECT_EQ(from_value<std::optional<int>>(Value{7}), 7);
}

TEST(Value, OneOfAnotherFormDoesNotComeBack) {
  EXPECT_THROW(from_value<double>(Value{true}), std::bad_variant_access);
  EXPECT_THROW(from_value<std::uint8_t>(Value{300}), std::out_of_range);
  EXPECT_THROW(from_value<Gait>(Value{std::string{"Hover"}}), std::out_of_range);
  EXPECT_THROW(Value{Gait::Hover}, std::out_of_range);
  EXPECT_THROW(from_value<Point>(Value{Record{{"north", 1.0}}}), std::invalid_argument);
  EXPECT_THROW(from_value<Point>(Value{Record{{"east", 2.0}, {"north", 1.0}, {"depth", 3.0}}}),
               std::invalid_argument);
}

TEST(Coerce, PutsAValueInItsTypesForm) {
  EXPECT_EQ(coerce(Value{3}, Type::Float), Value{3.0});
  EXPECT_FALSE(coerce(Value{3.5}, Type::Int));
  EXPECT_FALSE(coerce(Value{std::string{"3"}}, Type::Float));
  EXPECT_FALSE(coerce(Value{}, Type::Bool));
  EXPECT_FALSE(coerce(Value{Duration{1}}, Type::Time));
  EXPECT_EQ(coerce(Value{}, type_of<std::optional<double>>()), Value{});
  EXPECT_EQ(coerce(Value{2}, type_of<std::optional<double>>()), Value{2.0});
  EXPECT_EQ(coerce(Value{List{1, 2.5}}, type_of<Vec>()), (Value{Vec{1, 2.5}}));
  EXPECT_FALSE(coerce(Value{List{1, true}}, type_of<Vec>()));
  EXPECT_EQ(coerce(Value{std::string{"Survey"}}, type_of<Gait>()), Value{Gait::Survey});
  EXPECT_FALSE(coerce(Value{std::string{"Hover"}}, type_of<Gait>()));
}

TEST(Coerce, ReadsAStructAsAFileWouldWriteIt) {
  // Any order, ints for floats, optional fields left out.
  const Value written = Record{
      {"notes", List{}},
      {"gait", std::string{"Transit"}},
      {"radius", 5},
      {"at", Record{{"depth", 3}, {"north", 1}, {"east", 2}}},
  };
  const std::optional<Value> typed = coerce(written, type_of<Waypoint>());
  ASSERT_TRUE(typed);
  EXPECT_EQ(from_value<Waypoint>(typed.value_or(Value{})),
            (Waypoint{.at = {.north = 1, .east = 2, .depth = 3},
                      .radius = 5,
                      .gait = Gait::Transit,
                      .lap = std::nullopt,
                      .notes = {}}));

  const Type point = type_of<Point>();
  EXPECT_FALSE(coerce(Value{Record{{"north", 1}, {"east", 2}}}, point)) << "a field missing";
  EXPECT_FALSE(coerce(Value{Record{{"north", 1}, {"east", 2}, {"depth", 3}, {"up", 4}}}, point));
  EXPECT_FALSE(coerce(Value{Record{{"north", 1}, {"east", 2}, {"depth", 3}, {"north", 1}}}, point));
  EXPECT_FALSE(coerce(Value{Record{{"north", 1}, {"east", 2}, {"depth", true}}}, point));
  EXPECT_FALSE(coerce(Value{Vec{1, 2, 3}}, point));
}

Port takes(Type type) { return in("point", std::move(type), ""); }
NodeManifest node(std::string name, Type type) {
  return {.name = std::move(name),
          .kind = Kind::Condition,
          .description = "",
          .ports = {takes(std::move(type))},
          .make = [] { return std::unique_ptr<Node>{}; }};
}

TEST(Registry, KeepsOneDescriptionPerTypeName) {
  Registry registry;
  registry.add(node("Near", type_of<Waypoint>()));
  registry.add(node("Far", type_of<std::vector<Point>>()));
  ASSERT_EQ(registry.types().size(), 3);
  EXPECT_EQ(registry.types().at("nav.Point"), type_of<Point>());
  EXPECT_TRUE(registry.types().contains("nav.Gait"));

  // Another plugin's nav.Point with other fields is refused, and leaves nothing behind.
  const Type flat{Type::Struct, {Type::Float, Type::Float}, "nav.Point", {"north", "east"}};
  EXPECT_THROW(registry.add(node("Flat", flat)), std::invalid_argument);
  EXPECT_THROW(registry.add(node("Flat", {Type::List, {{Type::Optional, {flat}}}})),
               std::invalid_argument);
  EXPECT_EQ(registry.find_node("Flat"), nullptr);
  EXPECT_THROW(registry.add(node("Odd", Type::List)), std::invalid_argument);
  EXPECT_EQ(registry.types().size(), 3);

  const auto make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
    return std::make_unique<Io>();
  };
  EXPECT_THROW(registry.add(IoManifest{.name = "gps",
                                       .description = "",
                                       .telemetry = {telemetry("nav.fix", flat, "")},
                                       .commands = {},
                                       .make = make}),
               std::invalid_argument);
  EXPECT_TRUE(registry.ios().empty());
}
}  // namespace
