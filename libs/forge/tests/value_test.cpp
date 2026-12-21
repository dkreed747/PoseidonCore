#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>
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
  float radius = 5;
  Gait gait = Gait::Survey;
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

// Defaults an author may well write: not a number for "not set", a default the enum's line left
// out, a nested struct that differs from its own type's default, one that differs every time.
inline int made = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
struct Ticket {
  int number = ++made;
};
POSEIDON_STRUCT(Ticket, "nav.Ticket", number)
struct Fix2d {
  double heading = std::numeric_limits<double>::quiet_NaN();
  Point at{.north = 1, .east = 2, .depth = 3};
  std::optional<double> error = 0.5;
};
POSEIDON_STRUCT(Fix2d, "nav.Fix2d", heading, at, error)
struct Stride {
  Gait gait = Gait::Hover;
};
POSEIDON_STRUCT(Stride, "nav.Stride", gait)
struct Chart {
  Chart() { throw std::runtime_error("no chart file"); }
  int scale = 1;
};
POSEIDON_STRUCT(Chart, "nav.Chart", scale)
}  // namespace nav

namespace {
using namespace poseidon;
using Floats = std::vector<double>;
using nav::Gait;
using nav::Point;
using nav::Waypoint;

const Waypoint kHome{.at = {.north = 1, .east = 2, .depth = 3},
                     .radius = 5,
                     .gait = Gait::Survey,
                     .lap = std::nullopt,
                     .notes = {"dock"}};

std::vector<std::string> names_of(const Type& type) {
  std::vector<std::string> names;
  names.reserve(type.fields.size());
  for (const FieldSpec& field : type.fields) {
    names.push_back(field.name);
  }
  return names;
}

TEST(Type, IsDerivedFromThePlainTypeAndNamed) {
  const Type point = type_of<Point>();
  EXPECT_EQ(point, Type::structure("nav.Point", {{"north", Type::Float, 0.0},
                                                 {"east", Type::Float, 0.0},
                                                 {"depth", Type::Float, 0.0}}));
  const Type waypoint = type_of<Waypoint>();
  EXPECT_EQ(names_of(waypoint), (std::vector<std::string>{"at", "radius", "gait", "lap", "notes"}));
  EXPECT_EQ(waypoint.fields.at(0).type, point);
  EXPECT_EQ(waypoint.fields.at(2).type, Type::enumeration("nav.Gait", {"Transit", "Survey"}));
  EXPECT_EQ(type_name(waypoint), "nav.Waypoint");
  EXPECT_EQ(type_name(waypoint.fields.at(3).type), "optional<int>");
  EXPECT_EQ(type_name(type_of<std::vector<std::vector<Time>>>()), "list<list<time>>");
  EXPECT_EQ(malformed(waypoint), "");
}

TEST(Type, ItsNameReadsBackAsTheType) {
  const TypeTable types{{"nav.Point", type_of<Point>()}, {"nav.Gait", type_of<Gait>()}};
  for (const Type& type :
       {Type{Type::Bool}, Type{Type::Int}, Type{Type::Float}, Type{Type::String}, Type{Type::Id},
        Type{Type::Time}, Type{Type::Duration}, type_of<Point>(), type_of<Gait>(),
        type_of<std::vector<Point>>(), type_of<std::optional<std::vector<std::vector<double>>>>(),
        type_of<std::vector<std::optional<Gait>>>()}) {
    EXPECT_EQ(type_from_name(type_name(type), types), type) << type_name(type);
  }
  for (const char* bad : {"heading", "vec", "list", "optional", "list<>", "list<float", "float>",
                          "list<float>>", "bool<", "int<x>", "nav.Waypoint",
                          "optional<optional<int>>", "struct", "enum", " int", ""}) {
    EXPECT_FALSE(type_from_name(bad, types)) << bad;
  }
  EXPECT_FALSE(type_from_name("nav.Point", {})) << "no table, no struct";
  // A name nested without end is no type, and is refused without a deep stack.

  const auto nested = [](std::size_t levels) {
    std::string name;
    for (std::size_t level = 0; level < levels; ++level) {
      name += "list<";
    }
    return name + "int" + std::string(levels, '>');
  };
  EXPECT_TRUE(type_from_name(nested(16), types));
  EXPECT_FALSE(type_from_name(nested(17), types));
  EXPECT_FALSE(type_from_name(nested(100'000), types));
}

TEST(Type, AMalformedOneSaysWhy) {
  const auto named = [](Type type, const char* name) {
    type.name = name;
    return type;
  };
  const Type gait = Type::enumeration("nav.Gait", {"Walk"});
  EXPECT_NE(malformed(named(Type::Float, "nav.Float")), "");
  for (const char* name :
       {"Gait", "nav.", ".Gait", "nav..Gait", "list<nav.Gait>", "nav.Ga it", "nav.9Gait", ""}) {
    EXPECT_NE(malformed(named(gait, name)), "") << name;
  }
  EXPECT_EQ(malformed(named(gait, "nav.sea.Gait_2")), "");
  for (const std::vector<std::string>& symbols :
       {std::vector<std::string>{}, {"Walk", "Walk"}, {"Wa-lk"}}) {
    EXPECT_NE(malformed(Type::enumeration("nav.Gait", symbols)), "");
  }
  const auto with = [](std::vector<FieldSpec> fields) {
    return malformed(Type::structure("nav.Point", std::move(fields)));
  };
  EXPECT_EQ(with({{"north", Type::Float, 0.0}}), "");
  EXPECT_NE(with({}), "");
  EXPECT_NE(with({{"", Type::Float, 0.0}}), "");
  EXPECT_NE(with({{"north", Type::Float, 0.0}, {"north", Type::Float, 0.0}}), "");
  EXPECT_NE(with({{"north", Type::List, List{}}}), "");
  EXPECT_NE(with({{"gait", Type::enumeration("nav.Gait", {"Walk", "Walk"}), "Walk"}}), "");
  EXPECT_NE(with({{"north", Type::Float, {}}}), "") << "no default";
  EXPECT_NE(with({{"north", Type::Float, 1}}), "") << "an int";
  EXPECT_NE(with({{"to", type_of<Point>(), Record{}}}), "");
  // What one kind has, another does not.
  Type both = type_of<Point>();
  both.symbols = {"Walk"};
  EXPECT_NE(malformed(both), "");
  both = gait;
  both.fields = type_of<Point>().fields;
  EXPECT_NE(malformed(both), "");
  both = gait;
  both.item = {Type::Int};
  EXPECT_NE(malformed(both), "");
  EXPECT_NE(malformed(Type::List), "");
  Type two{Type::List, Type::Int};
  two.item.emplace_back(Type::Int);
  EXPECT_NE(malformed(two), "");
  EXPECT_NE(malformed({Type::List, {Type::Optional, Type::List}}), "");
  EXPECT_NE(malformed({Type::Optional, {Type::Optional, Type::Int}}), "");
}

TEST(Type, IsTheSameOnlyWhenEveryPartIs) {
  const Type point = Type::structure("nav.Point", {{"north", Type::Float, 0.0}});
  EXPECT_NE(point, Type::structure("nav.Spot", {{"north", Type::Float, 0.0}}));
  EXPECT_NE(point, Type::structure("nav.Point", {{"east", Type::Float, 0.0}}));
  const Type maybe = Type::structure("nav.Lap", {{"best", {Type::Optional, Type::Int}, {}}});
  EXPECT_NE(maybe, Type::structure("nav.Lap", {{"best", {Type::Optional, Type::Float}, {}}}));
  EXPECT_NE(Type::enumeration("nav.Gait", {"Walk"}), Type::enumeration("nav.Gait", {"Run"}));
  EXPECT_NE(type_of<std::vector<int>>(), type_of<std::vector<double>>());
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
  EXPECT_EQ(from_value<Floats>(Value{Floats{1, 2}}), (Floats{1, 2}));
  EXPECT_EQ(from_value<std::optional<int>>(Value{7}), 7);
}

TEST(Value, AStructCarriesItsBaseClassesFields) {
  const nav::Fix fix{{.north = 1, .east = 2, .depth = 3}, 0.5};
  EXPECT_EQ(names_of(type_of<nav::Fix>()),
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
  EXPECT_EQ(refusal<Point>(Value{Floats{1, 2, 3}}), "holds a list, not the nav.Point wanted");
  EXPECT_EQ(refusal<std::vector<Point>>(Value{List{Point{}, Record{{"north", 1.0}}}}),
            "field '[1]' does not hold a nav.Point");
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
  EXPECT_EQ(refusal<std::uint8_t>(Value{300}), "holds 300, not an int from 0 to 255");
}

TEST(Value, OneOfAnotherFormDoesNotComeBack) {
  EXPECT_THROW(from_value<double>(Value{true}), std::invalid_argument);
  EXPECT_THROW(from_value<Gait>(Value{std::string{"Hover"}}), std::out_of_range);
  EXPECT_THROW(Value{Gait::Hover}, std::out_of_range);
  try {
    const Value stride = nav::Stride{};
    FAIL() << to_text(stride);
  } catch (const std::out_of_range& error) {
    EXPECT_STREQ(error.what(), "field 'gait' holds a value that nav.Gait does not list");
  }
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
  EXPECT_EQ(coerce(Value{List{1, 2.5}}, type_of<Floats>()), (Value{Floats{1, 2.5}}));
  EXPECT_FALSE(coerce(Value{List{1, true}}, type_of<Floats>()));
  EXPECT_EQ(coerce(Value{std::string{"Survey"}}, type_of<Gait>()), Value{Gait::Survey});
  EXPECT_FALSE(coerce(Value{std::string{"Hover"}}, type_of<Gait>()));
  // Nothing fits a list or an optional of no type.
  EXPECT_FALSE(coerce(Value{List{}}, Type::List));
  EXPECT_FALSE(coerce(Value{}, Type::Optional));
}

TEST(Coerce, AnIntFitsOnlyWhatItsCppIntegerHolds) {
  const auto refusal = [](const Value& value, const Type& type) {
    return coerce(value, type).error_or("fits");
  };
  const Type byte = type_of<std::uint8_t>();
  EXPECT_EQ(refusal(Value{0}, byte), "fits");
  EXPECT_EQ(refusal(Value{255}, byte), "fits");
  EXPECT_EQ(refusal(Value{256}, byte), "holds 256, not an int from 0 to 255");
  EXPECT_EQ(refusal(Value{-1}, byte), "holds -1, not an int from 0 to 255");
  EXPECT_EQ(refusal(Value{std::int64_t{1} << 31}, type_of<std::int32_t>()),
            "holds 2147483648, not an int from -2147483648 to 2147483647");
  EXPECT_EQ(refusal(Value{-1}, type_of<std::uint64_t>()),
            "holds -1, not an int from 0 to 9223372036854775807");
  EXPECT_EQ(refusal(Value{std::numeric_limits<std::int64_t>::min()}, Type::Int), "fits");
  // Wherever the int is.
  EXPECT_EQ(refusal(Value{256}, type_of<std::optional<std::uint8_t>>()),
            "holds 256, not an int from 0 to 255");
  EXPECT_EQ(refusal(Value{List{1, 256}}, type_of<std::vector<std::uint8_t>>()),
            "field '[1]' holds 256, not an int from 0 to 255");
  // The range is no part of what a type is: an int port of any width reads any int key.
  EXPECT_EQ(byte, Type{Type::Int});
  EXPECT_EQ(type_hash(byte), type_hash(Type::Int));
}

TEST(Coerce, ReadsAStructAsAFileWouldWriteIt) {
  // Any order, ints for floats.
  const Value written = Record{
      {"notes", List{"dock"}},
      {"gait", std::string{"Transit"}},
      {"radius", 2},
      {"lap", 4},
      {"at", Record{{"depth", 3}, {"north", 1}, {"east", 2}}},
  };
  const Waypoint read{.at = {.north = 1, .east = 2, .depth = 3},
                      .radius = 2,
                      .gait = Gait::Transit,
                      .lap = 4,
                      .notes = {"dock"}};
  EXPECT_EQ(coerce(written, type_of<Waypoint>()), Value{read});
}

TEST(Coerce, AValueMovedInIsFittedWhereItIs) {
  Value value = kHome;
  const auto* record = std::get<Record>(value).data();
  const auto whole = coerce(std::move(value), type_of<Waypoint>());
  ASSERT_TRUE(whole.has_value());
  EXPECT_EQ(std::get<Record>(*whole).data(), record);
  EXPECT_EQ(*whole, Value{kHome});

  Value list = List{1, 2.5};  // also when an item changes
  const auto* items = std::get<List>(list).data();
  const auto floats = coerce(std::move(list), type_of<Floats>());
  ASSERT_TRUE(floats.has_value());
  EXPECT_EQ(std::get<List>(*floats).data(), items);
  EXPECT_EQ(*floats, (Value{Floats{1, 2.5}}));
}

TEST(Coerce, AFieldLeftOutTakesItsCppDefault) {
  // As it reads in C++: a Waypoint with only its depth set.
  Waypoint deep;
  deep.at.depth = 3;
  const Value written = Record{{"at", Record{{"depth", 3}}}};
  EXPECT_EQ(coerce(written, type_of<Waypoint>()), Value{deep});
  EXPECT_EQ(coerce(Value{Record{}}, type_of<Waypoint>()), Value{Waypoint{}});
  EXPECT_EQ(type_of<Waypoint>().fields.at(1).fallback, Value{5.0});

  // A nested struct left out is the outer struct's default for it. One given in part is filled
  // from its own type. An optional with a default takes it, unless the value says nothing.
  const Type fix = type_of<nav::Fix2d>();
  const auto filled = coerce(Value{Record{}}, fix).value_or(Value{});
  EXPECT_EQ(from_value<nav::Fix2d>(filled).at, (Point{.north = 1, .east = 2, .depth = 3}));
  EXPECT_EQ(from_value<nav::Fix2d>(filled).error, 0.5);
  const auto partly = coerce(Value{Record{{"at", Record{{"east", 9}}}, {"error", Value{}}}}, fix);
  EXPECT_EQ(from_value<nav::Fix2d>(partly.value_or(Value{})).at,
            (Point{.north = 0, .east = 9, .depth = 0}));
  EXPECT_EQ(from_value<nav::Fix2d>(partly.value_or(Value{})).error, std::nullopt);
}

TEST(Coerce, ARefusalNamesTheFieldAndWhatItHeld) {
  const Type point = type_of<Point>();
  const auto refusal = [](const Value& value, const Type& type) {
    return coerce(value, type).error_or("fits");
  };
  EXPECT_EQ(refusal(Value{3.5}, Type::Int), "holds a float, not the int wanted");
  EXPECT_EQ(refusal(Value{Floats{1, 2, 3}}, point),
            "holds a list, not the nav.Point wanted: its fields are north, east, depth");
  EXPECT_EQ(refusal(Value{Record{{"north", 1}, {"up", 4}}}, point),
            "holds a field 'up', not one of nav.Point: north, east, depth");
  EXPECT_EQ(refusal(Value{Record{{"north", 1}, {"north", 1}}}, point), "holds field 'north' twice");
  EXPECT_EQ(refusal(Value{Record{{"north", Value{}}}}, point),
            "field 'north' holds nothing, not the float wanted");
  EXPECT_EQ(refusal(Value{Record{{"at", Record{{"depth", true}}}}}, type_of<Waypoint>()),
            "field 'at.depth' holds a bool, not the float wanted");
  EXPECT_EQ(refusal(Value{Record{{"gait", "Hover"}}}, type_of<Waypoint>()),
            "field 'gait' holds \"Hover\", not one of nav.Gait: Transit, Survey");
  EXPECT_EQ(refusal(Value{List{Point{}, Record{{"east", "far"}}}}, type_of<std::vector<Point>>()),
            "field '[1].east' holds \"far\", not the float wanted");
  EXPECT_EQ(refusal(Value{Record{{"notes", List{"dock", 2}}}}, type_of<Waypoint>()),
            "field 'notes[1]' holds an int, not the string wanted");
}

TEST(Text, WritesAValueOnOneLineAsAFileWould) {
  EXPECT_EQ(to_text(Value{}), "~");
  EXPECT_EQ(to_text(Value{true}), "true");
  EXPECT_EQ(to_text(Value{-3}), "-3");
  EXPECT_EQ(to_text(Value{2.0}), "2.0");
  EXPECT_EQ(to_text(Value{1e300}), "1e+300");
  EXPECT_EQ(to_text(Value{-std::numeric_limits<double>::infinity()}), "-.inf");
  EXPECT_EQ(to_text(Value{std::numeric_limits<double>::quiet_NaN()}), ".nan");
  EXPECT_EQ(to_text(Value{"say \"hi\"\n\r\t\\"}), R"("say \"hi\"\n\r\t\\")");
  EXPECT_EQ(to_text(Value{1e6}), "1e+06") << "as std::format spells it";
  EXPECT_EQ(to_text(Value{kHome}),
            "{at: {north: 1.0, east: 2.0, depth: 3.0}, radius: 5.0, gait: \"Survey\", lap: ~, "
            "notes: [\"dock\"]}");
}

TEST(Text, AnIdATimeAndADurationReadBackFromTheirText) {
  using namespace std::chrono_literals;
  const Id uuid{{0x12, 0x3e, 0x45, 0x67, 0xe8, 0x9b, 0x12, 0xd3, 0xa4, 0x56, 0x42, 0x66, 0x14, 0x17,
                 0x40, 0x00}};
  const Time dawn = std::chrono::sys_days{std::chrono::year{2026} / 12 / 16} + 5h + 19min + 17s;
  const std::vector<std::pair<Value, std::string>> forms{
      {uuid, "123e4567-e89b-12d3-a456-426614174000"},
      {dawn, "2026-12-16T05:19:17Z"},
      {dawn + 500ms, "2026-12-16T05:19:17.5Z"},
      {dawn + 1ns, "2026-12-16T05:19:17.000000001Z"},
      {Time{-1s}, "1969-12-31T23:59:59Z"},
      {Duration{90s}, "90s"},
      {Duration{2h}, "2h"},
      {Duration{-1500ms}, "-1500ms"},
      {Duration{0}, "0s"},
      {Duration{7}, "7ns"},
      {Duration::max(), "9223372036854775807ns"},
      {Duration::min(), "-9223372036854775808ns"},
      {Time::max(), "2262-04-11T23:47:16.854775807Z"},
      {Time::min(), "1677-09-21T00:12:43.145224192Z"},
      {Time{Duration{-1}}, "1969-12-31T23:59:59.999999999Z"},
  };
  for (const auto& [value, text] : forms) {
    EXPECT_EQ(to_text(value), text);
    const Type type = static_cast<Type::Kind>(value.index() - 1);
    EXPECT_EQ(coerce(Value{text}, type), value) << text;
    EXPECT_EQ(coerce(value, type), value) << text;
  }
  EXPECT_EQ(coerce(Value{"123E4567-E89B-12D3-A456-426614174000"}, Type::Id), Value{uuid});
  EXPECT_EQ(coerce(Value{"3min"}, Type::Duration), Value{Duration{180s}});
  EXPECT_EQ(
      coerce(Value{"3 min"}, Type::Duration).error_or(""),
      "holds \"3 min\", not a duration such as 90s: a whole count and ns, us, ms, s, min or h");
  for (const char* bad : {"", "s", "90", "1.5s", "90sec", "+5s", "--5s", "9223372036854775807s",
                          "99999999999999999999ns", "-9223372036854775809ns", "-9223372037s"}) {
    EXPECT_FALSE(coerce(Value{bad}, Type::Duration)) << bad;
  }
  EXPECT_EQ(coerce(Value{"noon"}, Type::Time).error_or(""),
            "holds \"noon\", not a time in UTC that ends in Z, such as 2026-12-16T05:19:17Z");
  for (const char* bad :
       {"2026-12-16T05:19:17", "2026-12-16 05:19:17Z", "2026-13-16T05:19:17Z",
        "2026-02-30T05:19:17Z", "2026-12-16T24:00:00Z", "2026-12-16T05:19:60Z",
        "2026-12-16T05:19:17.Z", "2026-12-16T05:19:17.0000000001Z", "2026-12-16T05:19:17+01:00",
        "1600-01-01T00:00:00Z", "2300-01-01T00:00:00Z", "2026-12-16T05:19:1xZ",
        "2262-04-11T23:47:16.854775808Z", "1677-09-21T00:12:43.145224191Z", "2262-04-11T23:47:17Z",
        "1677-09-21T00:12:43Z"}) {
    EXPECT_FALSE(coerce(Value{bad}, Type::Time)) << bad;
  }
  EXPECT_EQ(coerce(Value{"123e4567"}, Type::Id).error_or(""),
            "holds \"123e4567\", not an id such as 123e4567-e89b-12d3-a456-426614174000");
  for (const char* bad :
       {"123e4567-e89b-12d3-a456-42661417400", "123e4567e89b-12d3-a456-4266141740000",
        "123e4567-e89b-12d3-a456-42661417400g"}) {
    EXPECT_FALSE(coerce(Value{bad}, Type::Id)) << bad;
  }
  // A string stays a string where a string is wanted, and a number is no duration.
  EXPECT_EQ(coerce(Value{"90s"}, Type::String), Value{"90s"});
  EXPECT_EQ(coerce(Value{90}, Type::Duration).error_or(""),
            "holds an int, not a duration such as 90s: a whole count and ns, us, ms, s, min or h");
  EXPECT_EQ(coerce(Value{}, Type::Time).error_or(""),
            "holds nothing, not a time in UTC that ends in Z, such as 2026-12-16T05:19:17Z");
}

TEST(Type, ItsHashIsOfItsWholeDescription) {
  EXPECT_EQ(described(type_of<Waypoint>()),
            "nav.Waypoint{at:nav.Point{north:float=0.0,east:float=0.0,depth:float=0.0}="
            "{north: 0.0, east: 0.0, depth: 0.0},radius:float=5.0,"
            "gait:nav.Gait(Transit,Survey)=\"Survey\",lap:optional<int>=~,notes:list<string>=[]}");
  EXPECT_EQ(described(type_of<std::vector<double>>()), "list<float>");
  EXPECT_EQ(type_hash(Type::Float), 0xa00a62a942b20165U);
  EXPECT_EQ(type_hash(type_of<Point>()), 0xdc4fc29ff64273beU);

  // Another default, another type: a mission that leaves the field out would fly differently.
  Type wider = type_of<Waypoint>();
  wider.fields.at(1).fallback = 6.0;
  EXPECT_NE(wider, type_of<Waypoint>());
  EXPECT_NE(type_hash(wider), type_hash(type_of<Waypoint>()));
  Type deeper = type_of<Waypoint>();
  deeper.fields.at(0).type.fields.at(2).fallback = 1.0;
  EXPECT_NE(type_hash(deeper), type_hash(type_of<Waypoint>()));
}

TEST(Type, ADefaultMayBeNotANumberOrAnything) {
  const Type fix = type_of<nav::Fix2d>();
  EXPECT_EQ(fix, type_of<nav::Fix2d>()) << "NaN differs from itself, the type does not";
  EXPECT_EQ(malformed(fix), "");
  EXPECT_EQ(type_hash(fix), type_hash(type_of<nav::Fix2d>()));
  // A default that is another each time it is made is described once, and is one type.
  EXPECT_EQ(type_of<nav::Ticket>(), type_of<nav::Ticket>());
  EXPECT_EQ(type_of<nav::Ticket>().fields.at(0).fallback, Value{1});
  // What a struct's own constructor throws is passed on as it is.
  EXPECT_THROW(type_of<nav::Chart>(), std::runtime_error);
  // A default the enum's line does not list cannot be carried, and says where.
  try {
    type_of<nav::Stride>();
    FAIL();
  } catch (const std::logic_error& error) {
    EXPECT_STREQ(
        error.what(),
        "nav.Stride: the default of field 'gait' holds a value that nav.Gait does not list. Give "
        "the field a default that its type can carry");
  }
}

// Two plugins' views of one struct, which differ in an int's width.
namespace narrow {
struct Lap {
  std::uint8_t count = 1;
};
POSEIDON_STRUCT(Lap, "nav.Lap", count)
struct Laps {
  std::vector<Lap> each;
};
POSEIDON_STRUCT(Laps, "nav.Laps", each)
}  // namespace narrow
namespace wide {
struct Lap {
  int count = 1;
};
POSEIDON_STRUCT(Lap, "nav.Lap", count)
}  // namespace wide

Port takes(Type type) { return in("point", std::move(type), ""); }
NodeManifest node(std::string name, Type type) {
  return {.name = std::move(name),
          .kind = Kind::Condition,
          .description = "",
          .ports = {takes(std::move(type))},
          .make = [] { return std::unique_ptr<Node>{}; }};
}

TEST(Registry, KeepsNoIntRangeSoLoadOrderDoesNotMatter) {
  Registry registry;
  registry.add(node("Narrow", type_of<narrow::Laps>()));
  registry.add(node("Wide", type_of<wide::Lap>()));
  const Value lap = Record{{"count", Value{300}}};
  const Value laps = Record{{"each", List{lap}}};
  EXPECT_EQ(coerce(lap, registry.types().at("nav.Lap")), lap);
  EXPECT_EQ(coerce(laps, registry.types().at("nav.Laps")), laps);
  // Each node's port still refuses what its own integer cannot hold.
  EXPECT_FALSE(coerce(laps, registry.nodes().at(0).ports.at(0).type));
  EXPECT_TRUE(coerce(lap, registry.nodes().at(1).ports.at(0).type));
}

TEST(Registry, KeepsOneDescriptionPerTypeName) {
  Registry registry;
  registry.add(node("Near", type_of<Waypoint>()));
  registry.add(node("Far", type_of<std::vector<Point>>()));
  ASSERT_EQ(registry.types().size(), 3);
  EXPECT_EQ(registry.types().at("nav.Point"), type_of<Point>());
  EXPECT_TRUE(registry.types().contains("nav.Gait"));

  // Another plugin's nav.Point with other fields is refused, and leaves nothing behind.
  const Type flat =
      Type::structure("nav.Point", {{"north", Type::Float, 0.0}, {"east", Type::Float, 0.0}});
  try {
    registry.add(node("Flat", flat));
    FAIL();
  } catch (const std::invalid_argument& error) {
    EXPECT_STREQ(error.what(),
                 "type 'nav.Point' is already registered by another plugin as "
                 "nav.Point{north:float=0.0,east:float=0.0,depth:float=0.0}, not "
                 "nav.Point{north:float=0.0,east:float=0.0}");
  }
  // The same fields with another default are another type too.
  Type shifted = type_of<Point>();
  shifted.fields.at(2).fallback = 10.0;
  EXPECT_THROW(registry.add(node("Shifted", shifted)), std::invalid_argument);
  EXPECT_THROW(registry.add(node("Flat", {Type::List, {Type::Optional, flat}})),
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
