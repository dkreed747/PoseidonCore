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

// Types that convert to a scalar on their own are still held as they are described.
enum Mode : std::uint8_t { Idle, Transit, Survey };  // NOLINT(cppcoreguidelines-use-enum-class)
POSEIDON_ENUM(Mode, "nav.Mode", Idle, Transit, Survey)
struct Depth {
  double metres = 0;
  explicit(false) operator double() const { return metres; }  // NOLINT
};
POSEIDON_STRUCT(Depth, "nav.Depth", metres)

struct Tree {
  std::string name;
  std::vector<Tree> kids;
};
POSEIDON_STRUCT(Tree, "nav.Tree", name, kids)
// A base class's fields are listed like the struct's own.
struct Fix : Point {
  double error = 0;
  bool operator==(const Fix&) const = default;
};
POSEIDON_STRUCT(Fix, "nav.Fix", north, east, depth, error)

struct Forest {
  Tree oak;
};
POSEIDON_STRUCT(Forest, "nav.Forest", oak)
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

TEST(Type, AFileNamesOnlyTheOldFive) {
  for (const Type& type :
       {Type{Type::Bool}, Type{Type::Int}, Type{Type::Float}, Type{Type::String}}) {
    EXPECT_EQ(type_from_name(type_name(type)), type) << type_name(type);
  }
  EXPECT_EQ(type_from_name("vec"), type_of<Vec>());
  for (const char* bad : {"heading", "id", "time", "duration", "list", "optional", "list<float>",
                          "bool<", "int<x>", "nav.Point", ""}) {
    EXPECT_FALSE(type_from_name(bad)) << bad;
  }
}

TEST(Type, AMalformedOneSaysWhy) {
  EXPECT_NE(malformed(Type::List), "");
  EXPECT_NE(malformed({Type::Float, {}, "nav.Float"}), "");
  for (const char* name :
       {"Gait", "nav.", ".Gait", "nav..Gait", "list<nav.Gait>", "nav.Ga it", "nav.9Gait", ""}) {
    EXPECT_NE(malformed({Type::Enum, {}, name, {"Walk"}}), "") << name;
  }
  EXPECT_EQ(malformed({Type::Enum, {}, "nav.sea.Gait_2", {"Walk"}}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "nav.Gait", {"Walk", "Walk"}}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "nav.Gait", {"Wa-lk"}}), "");
  EXPECT_NE(malformed({Type::Enum, {}, "nav.Gait", {}}), "");
  EXPECT_NE(malformed({Type::Struct, {Type::Float}, "nav.Point", {"north", "east"}}), "");
  EXPECT_NE(malformed({Type::Struct, {Type::Float}, "nav.Point", {""}}), "");
  EXPECT_NE(malformed({Type::List, {{Type::Optional, {Type::List}}}}), "");
  EXPECT_NE(malformed({Type::Optional, {{Type::Optional, {Type::Int}}}}), "");
}

TEST(Type, AStructThatHoldsItselfHasNone) {
  EXPECT_THROW(type_of<nav::Tree>(), std::logic_error);
  for (int again = 0; again < 2; ++again) {
    try {
      type_of<nav::Forest>();
      FAIL();
    } catch (const std::logic_error& error) {
      EXPECT_STREQ(error.what(), "nav.Tree holds itself");
    }
  }
  static_assert(!Plain<char> && !Plain<wchar_t> && Plain<signed char> && Plain<std::uint8_t>);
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

TEST(Value, AStructCarriesItsBaseClassesFields) {
  const nav::Fix fix{{.north = 1, .east = 2, .depth = 3}, 0.5};
  EXPECT_EQ(type_of<nav::Fix>().names,
            (std::vector<std::string>{"north", "east", "depth", "error"}));
  EXPECT_EQ(from_value<nav::Fix>(Value{fix}), fix);
}

TEST(Value, ADescribedTypeIsHeldAsDescribedWhateverElseItConvertsTo) {
  EXPECT_EQ(Value{nav::Survey}, Value{"Survey"});
  EXPECT_EQ(from_value<nav::Mode>(Value{nav::Survey}), nav::Survey);
  const Value depth = nav::Depth{.metres = 4};
  EXPECT_EQ(depth, (Value{Record{{"metres", 4.0}}}));
  EXPECT_EQ(coerce(depth, type_of<nav::Depth>()), depth);
}

TEST(Value, AnIntThatDoesNotFitIsRefusedBothWays) {
  EXPECT_THROW(Value{std::uint64_t{1} << 63U}, std::out_of_range);
  EXPECT_EQ(Value{std::uint64_t{7}}, Value{7});
  EXPECT_THROW(from_value<std::uint8_t>(Value{300}), std::out_of_range);
  EXPECT_THROW(from_value<std::uint64_t>(Value{-1}), std::out_of_range);
}

// What a conversion that throws says.
template <class T>
std::string refusal(const Value& value) {
  try {
    from_value<T>(value);
  } catch (const std::exception& error) {
    return error.what();
  }
  return "";
}

TEST(Value, ARefusalSaysWhatWasHeldAndWhatWasWanted) {
  EXPECT_EQ(refusal<int>(Value{1.5}), "holds a float, not the int wanted");
  EXPECT_EQ(refusal<double>(Value{}), "holds nothing, not the float wanted");
  EXPECT_EQ(refusal<Point>(Value{Vec{1, 2, 3}}), "holds a list, not the nav.Point wanted");
  EXPECT_EQ(refusal<Waypoint>(Value{Record{{"at", 1.0}}}), "does not hold a nav.Waypoint");
}

TEST(Value, ARefusalInsideAStructNamesTheField) {
  Value home = kHome;
  std::get<Record>(std::get<Record>(home).front().value).at(1).value = "east";
  EXPECT_EQ(refusal<Waypoint>(home), "field 'at.east' holds a string, not the float wanted");
  EXPECT_EQ(refusal<nav::Fix>(
                Value{Record{{"north", 1.0}, {"east", 2.0}, {"depth", 3.0}, {"error", true}}}),
            "field 'error' holds a bool, not the float wanted");
  EXPECT_EQ(refusal<Gait>(Value{"Hover"}), "holds a symbol that nav.Gait does not list");
  EXPECT_EQ(refusal<std::uint8_t>(Value{300}), "holds an int too large for where it goes");
}

TEST(Value, OneOfAnotherFormDoesNotComeBack) {
  EXPECT_THROW(from_value<double>(Value{true}), std::invalid_argument);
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
  // Nothing fits a malformed type.
  EXPECT_FALSE(coerce(Value{List{}}, Type::List));
  EXPECT_FALSE(coerce(Value{}, Type::Optional));
  EXPECT_FALSE(coerce(Value{Record{}}, {Type::Struct, {}, "nav.Point", {"north"}}));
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
