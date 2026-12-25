#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "poseidon/registry.hpp"

// What a plugin author writes: plain types, and one line each.
namespace example {
struct Point {
  double x = 0;
  double y = 0;
  double z = 0;
  bool operator==(const Point&) const = default;
};
POSEIDON_STRUCT(Point, "example.Point", x, y, z)

enum class Gait : std::uint8_t { Transit, Survey, Hover };  // Hover is left out below
POSEIDON_ENUM(Gait, "example.Gait", Transit, Survey)

struct Waypoint {
  Point at;
  float radius = 5;
  Gait gait = Gait::Survey;
  std::optional<int> lap;
  std::vector<std::string> notes;
  bool operator==(const Waypoint&) const = default;
};
POSEIDON_STRUCT(Waypoint, "example.Waypoint", at, radius, gait, lap, notes)

// Types that convert to a scalar on their own are still held as they are described.
enum Mode : std::uint8_t { Idle, Transit, Survey };  // NOLINT(cppcoreguidelines-use-enum-class)
POSEIDON_ENUM(Mode, "example.Mode", Idle, Transit, Survey)
struct Length {
  double metres = 0;
  explicit(false) operator double() const { return metres; }  // NOLINT
};
POSEIDON_STRUCT(Length, "example.Length", metres)

struct Tree {
  std::string name;
  std::vector<Tree> kids;
};
POSEIDON_STRUCT(Tree, "example.Tree", name, kids)
// A base class's fields are listed like the struct's own.
struct Fix : Point {
  double error = 0;
  bool operator==(const Fix&) const = default;
};
POSEIDON_STRUCT(Fix, "example.Fix", x, y, z, error)
// A base class with no fields adds none, wherever it stands among the others.
struct Tag {};
struct Mark {};
struct Buoy : Tag, Point, Mark {
  double radius = 1;
};
POSEIDON_STRUCT(Buoy, "example.Buoy", x, y, z, radius)
struct Beacon : Buoy {
  std::string label;
};
static_assert(poseidon::detail::fields<Beacon>() == 5);  // so a line that leaves one out is refused
// A field may be of a base class's type, or of a base's base.
struct Leg : Fix {
  Point to;
  double speed = 1;
  Fix from;
  bool operator==(const Leg&) const = default;
};
POSEIDON_STRUCT(Leg, "example.Leg", x, y, z, error, to, speed, from)
// A line that leaves such a field out is still refused: Detour has no line, so it answers to Leg's.
struct Detour : Leg {
  Point around;
};
template <class T>
constexpr bool kListsEveryField =
    poseidon::detail::fields<T>() ==
    poseidon::detail::fields_listed<T>(poseidon_describe(static_cast<const T*>(nullptr)).members);
static_assert(kListsEveryField<Leg> && !kListsEveryField<Detour>);
// A field listed twice would hide one left out, as the number of them is right.
static_assert(poseidon::detail::repeats(std::tuple{&Leg::x, &Leg::speed, &Leg::x}) &&
              poseidon::detail::repeats(std::tuple{&Leg::to, &Leg::speed, &Leg::to}) &&
              !poseidon::detail::repeats(std::tuple{&Leg::x, &Leg::y, &Leg::to, &Leg::from}));

// As many names as a line is said to take.
static_assert(std::array{POSEIDON_EACH(+, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                                       18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
                                       33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
                                       48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62,
                                       63, 64)}
                  .size() == 64);

struct Forest {
  Tree oak;
};
POSEIDON_STRUCT(Forest, "example.Forest", oak)

// Defaults an author may well write: not a number for "required", a default the enum's line left
// out, a nested struct that differs from its own type's default, one that differs every time.
inline int made = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
struct Ticket {
  int number = ++made;
};
POSEIDON_STRUCT(Ticket, "example.Ticket", number)
struct Fix2d {
  double heading = std::numeric_limits<double>::quiet_NaN();
  Point at{.x = 1, .y = 2, .z = 3};
  std::optional<double> error = 0.5;
};
POSEIDON_STRUCT(Fix2d, "example.Fix2d", heading, at, error)
// A field of one base class's type, which itself holds a field of the other's.
struct Track : Fix2d, Point {
  Fix2d from;
};
POSEIDON_STRUCT(Track, "example.Track", heading, at, error, x, y, z, from)
static_assert(kListsEveryField<Track>);
struct Stride {
  Gait gait = Gait::Hover;
};
POSEIDON_STRUCT(Stride, "example.Stride", gait)
struct Chart {
  Chart() { throw std::runtime_error("no chart file"); }
  int scale = 1;
};
POSEIDON_STRUCT(Chart, "example.Chart", scale)
struct Depth {
  double metres = 0;
  std::optional<std::vector<float>> errors = std::nullopt;
  double note = 0;
};
POSEIDON_STRUCT(Depth, "example.Depth", metres, errors, note)
POSEIDON_DECIMALS(Depth, metres, 2)
POSEIDON_DECIMALS(Depth, errors, 0)
static_assert(poseidon::detail::HasDecimals<Depth, &Depth::metres>);
struct DeepLeg : Depth {
  int leg = 0;
};
POSEIDON_STRUCT(DeepLeg, "example.DeepLeg", metres, errors, note, leg)
}  // namespace example
namespace elsewhere {
[[maybe_unused]] constexpr std::uint8_t poseidon_decimals(
    const example::Depth* /*none*/, poseidon::detail::FieldTag<&example::Depth::note> /*which*/) {
  return 2;
}
static_assert(!poseidon::detail::HasDecimals<example::Depth, &example::Depth::note>);
}  // namespace elsewhere

namespace {
using namespace poseidon;
using Floats = std::vector<double>;
using example::Gait;
using example::Point;
using example::Waypoint;

const Waypoint kHome{.at = {.x = 1, .y = 2, .z = 3},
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
  EXPECT_EQ(point, Type::structure("example.Point", {{"x", Type::Float, 0.0},
                                                     {"y", Type::Float, 0.0},
                                                     {"z", Type::Float, 0.0}}));
  const Type waypoint = type_of<Waypoint>();
  EXPECT_EQ(names_of(waypoint), (std::vector<std::string>{"at", "radius", "gait", "lap", "notes"}));
  EXPECT_EQ(waypoint.fields.at(0).type, point);
  EXPECT_EQ(waypoint.fields.at(2).type, Type::enumeration("example.Gait", {"Transit", "Survey"}));
  EXPECT_EQ(type_name(waypoint), "example.Waypoint");
  EXPECT_EQ(type_name(waypoint.fields.at(3).type), "optional<int>");
  EXPECT_EQ(type_name(type_of<std::vector<std::vector<Time>>>()), "list<list<time>>");
  EXPECT_EQ(malformed(waypoint), "");
}

TEST(Type, ItsNameReadsBackAsTheType) {
  const TypeTable types{{"example.Point", type_of<Point>()}, {"example.Gait", type_of<Gait>()}};
  for (const Type& type :
       {Type{Type::Bool}, Type{Type::Int}, Type{Type::Float}, Type{Type::String}, Type{Type::Id},
        Type{Type::Time}, Type{Type::Duration}, type_of<Point>(), type_of<Gait>(),
        type_of<std::vector<Point>>(), type_of<std::optional<std::vector<std::vector<double>>>>(),
        type_of<std::vector<std::optional<Gait>>>()}) {
    EXPECT_EQ(type_from_name(type_name(type), types), type) << type_name(type);
  }
  for (const char* bad : {"heading", "vec", "list", "optional", "list<>", "list<float", "float>",
                          "list<float>>", "bool<", "int<x>", "example.Waypoint",
                          "optional<optional<int>>", "struct", "enum", " int", ""}) {
    EXPECT_FALSE(type_from_name(bad, types)) << bad;
  }
  EXPECT_FALSE(type_from_name("example.Point", {})) << "no table, no struct";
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
  const Type gait = Type::enumeration("example.Gait", {"Walk"});
  EXPECT_NE(malformed(named(Type::Float, "example.Float")), "");
  for (const char* name : {"Gait", "example.", ".Gait", "example..Gait", "list<example.Gait>",
                           "example.Ga it", "example.9Gait", ""}) {
    EXPECT_NE(malformed(named(gait, name)), "") << name;
  }
  EXPECT_EQ(malformed(named(gait, "example.sea.Gait_2")), "");
  for (const std::vector<std::string>& symbols :
       {std::vector<std::string>{}, {"Walk", "Walk"}, {"Wa-lk"}}) {
    EXPECT_NE(malformed(Type::enumeration("example.Gait", symbols)), "");
  }
  const auto with = [](std::vector<FieldSpec> fields) {
    return malformed(Type::structure("example.Point", std::move(fields)));
  };
  EXPECT_EQ(with({{"x", Type::Float, 0.0}}), "");
  EXPECT_NE(with({}), "");
  EXPECT_NE(with({{"", Type::Float, 0.0}}), "");
  EXPECT_NE(with({{"x", Type::Float, 0.0}, {"x", Type::Float, 0.0}}), "");
  EXPECT_NE(with({{"x", Type::List, List{}}}), "");
  EXPECT_NE(with({{"gait", Type::enumeration("example.Gait", {"Walk", "Walk"}), "Walk"}}), "");
  EXPECT_NE(with({{"x", Type::Float, {}}}), "") << "no default";
  EXPECT_NE(with({{"x", Type::Float, 1}}), "") << "an int";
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
  const Type point = Type::structure("example.Point", {{"x", Type::Float, 0.0}});
  EXPECT_NE(point, Type::structure("example.Spot", {{"x", Type::Float, 0.0}}));
  EXPECT_NE(point, Type::structure("example.Point", {{"y", Type::Float, 0.0}}));
  const Type maybe = Type::structure("example.Lap", {{"best", {Type::Optional, Type::Int}, {}}});
  EXPECT_NE(maybe, Type::structure("example.Lap", {{"best", {Type::Optional, Type::Float}, {}}}));
  EXPECT_NE(Type::enumeration("example.Gait", {"Walk"}),
            Type::enumeration("example.Gait", {"Run"}));
  EXPECT_NE(type_of<std::vector<int>>(), type_of<std::vector<double>>());
}

TEST(Type, AStructThatHoldsItselfHasNone) {
  EXPECT_THROW(type_of<example::Tree>(), std::logic_error);
  for (int again = 0; again < 2; ++again) {
    try {
      type_of<example::Forest>();
      FAIL();
    } catch (const std::logic_error& error) {
      EXPECT_STREQ(error.what(), "example.Tree holds itself");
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
  EXPECT_EQ(record.at(0).value, (Value{Record{{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}}));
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
  const example::Fix fix{{.x = 1, .y = 2, .z = 3}, 0.5};
  EXPECT_EQ(names_of(type_of<example::Fix>()), (std::vector<std::string>{"x", "y", "z", "error"}));
  EXPECT_EQ(from_value<example::Fix>(Value{fix}), fix);
  EXPECT_EQ(names_of(type_of<example::Buoy>()),
            (std::vector<std::string>{"x", "y", "z", "radius"}));
  example::Buoy buoy;
  buoy.y = 2;
  EXPECT_EQ(from_value<example::Buoy>(Value{buoy}).y, 2);
}

TEST(Value, AStructCarriesAFieldOfItsBaseClassesType) {
  example::Leg leg;
  leg.x = 1;
  leg.to.x = 2;
  leg.from.x = 3;
  EXPECT_EQ(names_of(type_of<example::Leg>()),
            (std::vector<std::string>{"x", "y", "z", "error", "to", "speed", "from"}));
  EXPECT_EQ(type_of<example::Leg>().fields.at(4).type, type_of<Point>());
  EXPECT_EQ(from_value<example::Leg>(Value{leg}), leg);
}

TEST(Value, ADescribedTypeIsHeldAsDescribedWhateverElseItConvertsTo) {
  EXPECT_EQ(Value{example::Survey}, Value{"Survey"});
  EXPECT_EQ(from_value<example::Mode>(Value{example::Survey}), example::Survey);
  const Value length = example::Length{.metres = 4};
  EXPECT_EQ(length, (Value{Record{{"metres", 4.0}}}));
  EXPECT_EQ(coerce(length, type_of<example::Length>()), length);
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
  EXPECT_EQ(refusal<Point>(Value{Floats{1, 2, 3}}), "holds a list, not the example.Point wanted");
  EXPECT_EQ(refusal<std::vector<Point>>(Value{List{Point{}, Record{{"x", 1.0}}}}),
            "item '[1]' does not hold a example.Point");
  EXPECT_EQ(refusal<Waypoint>(Value{Record{{"at", 1.0}}}), "does not hold a example.Waypoint");
}

TEST(Value, ARefusalInsideAStructNamesTheField) {
  Value home = kHome;
  std::get<Record>(std::get<Record>(home).front().value).at(1).value = "y";
  EXPECT_EQ(refusal<Waypoint>(home), "field 'at.y' holds a string, not the float wanted");
  EXPECT_EQ(
      refusal<example::Fix>(Value{Record{{"x", 1.0}, {"y", 2.0}, {"z", 3.0}, {"error", true}}}),
      "field 'error' holds a bool, not the float wanted");
  EXPECT_EQ(refusal<Gait>(Value{"Hover"}), "holds a symbol that example.Gait does not list");
  EXPECT_EQ(refusal<std::uint8_t>(Value{300}), "holds 300, not an int from 0 to 255");
}

TEST(Value, OneOfAnotherFormDoesNotComeBack) {
  EXPECT_THROW(from_value<double>(Value{true}), std::invalid_argument);
  EXPECT_THROW(from_value<Gait>(Value{std::string{"Hover"}}), std::out_of_range);
  EXPECT_THROW(Value{Gait::Hover}, std::out_of_range);
  try {
    const Value stride = example::Stride{};
    FAIL() << to_text(stride);
  } catch (const std::out_of_range& error) {
    EXPECT_STREQ(error.what(), "field 'gait' holds a value that example.Gait does not list");
  }
  EXPECT_THROW(from_value<Point>(Value{Record{{"x", 1.0}}}), std::invalid_argument);
  EXPECT_THROW(from_value<Point>(Value{Record{{"y", 2.0}, {"x", 1.0}, {"z", 3.0}}}),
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
            "item '[1]' holds 256, not an int from 0 to 255");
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
      {"at", Record{{"z", 3}, {"x", 1}, {"y", 2}}},
  };
  const Waypoint read{.at = {.x = 1, .y = 2, .z = 3},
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
  // As it reads in C++: a Waypoint with only its z set.
  Waypoint deep;
  deep.at.z = 3;
  const Value written = Record{{"at", Record{{"z", 3}}}};
  EXPECT_EQ(coerce(written, type_of<Waypoint>()), Value{deep});
  EXPECT_EQ(coerce(Value{Record{}}, type_of<Waypoint>()), Value{Waypoint{}});
  EXPECT_EQ(type_of<Waypoint>().fields.at(1).fallback, Value{5.0});

  // A nested struct left out is the outer struct's default for it. One given in part is filled
  // from its own type. An optional with a default takes it, unless the value says nothing.
  const Type fix = type_of<example::Fix2d>();
  const auto filled = coerce(Value{Record{{"heading", 0}}}, fix).value_or(Value{});
  EXPECT_EQ(from_value<example::Fix2d>(filled).at, (Point{.x = 1, .y = 2, .z = 3}));
  EXPECT_EQ(from_value<example::Fix2d>(filled).error, 0.5);
  const auto partly =
      coerce(Value{Record{{"heading", 0}, {"at", Record{{"y", 9}}}, {"error", Value{}}}}, fix);
  EXPECT_EQ(from_value<example::Fix2d>(partly.value_or(Value{})).at,
            (Point{.x = 0, .y = 9, .z = 0}));
  EXPECT_EQ(from_value<example::Fix2d>(partly.value_or(Value{})).error, std::nullopt);
}

TEST(Coerce, AFieldWhoseDefaultIsNotANumberIsRequired) {
  const Type fix = type_of<example::Fix2d>();
  const Type track = type_of<example::Track>();
  const auto refusal = [](const Value& value, const Type& type) {
    return coerce(value, type).error_or("fits");
  };
  EXPECT_EQ(refusal(Record{{"error", 1}}, fix), "field 'heading' is required");
  EXPECT_EQ(refusal(Record{{"heading", 90}}, track), "field 'from.heading' is required");
  EXPECT_EQ(refusal(Record{{"heading", 90}, {"from", Record{}}}, track),
            "field 'from.heading' is required");
  EXPECT_EQ(refusal(List{Record{{"heading", 1}}, Record{}}, {Type::List, fix}),
            "field '[1].heading' is required");
  EXPECT_EQ(refusal(Record{{"haeding", 90}}, fix),
            "holds a field 'haeding', not one of example.Fix2d: heading, at, error");
  EXPECT_EQ(refusal(Record{{"at", 1}}, fix),
            "field 'at' holds an int, not the example.Point wanted: its fields are x, y, z");
  EXPECT_EQ(refusal(Value{example::Fix2d{}}, fix), "fits");
  EXPECT_EQ(refusal(Record{{"heading", std::numeric_limits<double>::quiet_NaN()}}, fix), "fits");
  EXPECT_EQ(refusal(Value{}, {Type::Optional, fix}), "fits");
  EXPECT_EQ(malformed(track), "");
}

TEST(Coerce, ARefusalNamesTheFieldAndWhatItHeld) {
  const Type point = type_of<Point>();
  const auto refusal = [](const Value& value, const Type& type) {
    return coerce(value, type).error_or("fits");
  };
  EXPECT_EQ(refusal(Value{3.5}, Type::Int), "holds a float, not the int wanted");
  EXPECT_EQ(refusal(Value{Floats{1, 2, 3}}, point),
            "holds a list, not the example.Point wanted: its fields are x, y, z");
  EXPECT_EQ(refusal(Value{Record{{"x", 1}, {"up", 4}}}, point),
            "holds a field 'up', not one of example.Point: x, y, z");
  EXPECT_EQ(refusal(Value{Record{{"x", 1}, {"x", 1}}}, point), "holds field 'x' twice");
  EXPECT_EQ(refusal(Value{Record{{"x", Value{}}}}, point),
            "field 'x' holds nothing, not the float wanted");
  EXPECT_EQ(refusal(Value{Record{{"at", Record{{"z", true}}}}}, type_of<Waypoint>()),
            "field 'at.z' holds a bool, not the float wanted");
  EXPECT_EQ(refusal(Value{Record{{"gait", "Hover"}}}, type_of<Waypoint>()),
            "field 'gait' holds \"Hover\", not one of example.Gait: Transit, Survey");
  EXPECT_EQ(refusal(Value{List{Point{}, Record{{"y", "far"}}}}, type_of<std::vector<Point>>()),
            "field '[1].y' holds \"far\", not the float wanted");
  EXPECT_EQ(refusal(Value{Record{{"notes", List{"dock", 2}}}}, type_of<Waypoint>()),
            "item 'notes[1]' holds an int, not the string wanted");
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
  EXPECT_EQ(to_text(Value{Record{{"words", List{"$k", "$$k", "a$"}}}}),
            R"({words: ["$$k", "$$$k", "a$"]})");
  EXPECT_EQ(to_text(Value{1e6}), "1e+06") << "as std::format spells it";
  EXPECT_EQ(to_text(Value{kHome}),
            "{at: {x: 1.0, y: 2.0, z: 3.0}, radius: 5.0, gait: \"Survey\", lap: ~, "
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
  EXPECT_EQ(
      described(type_of<Waypoint>()),
      "example.Waypoint{at:example.Point{x:float=0.0,y:float=0.0,z:float=0.0}="
      "{x: 0.0, y: 0.0, z: 0.0},radius:float=5.0,"
      "gait:example.Gait(Transit,Survey)=\"Survey\",lap:optional<int>=~,notes:list<string>=[]}");
  EXPECT_EQ(described(type_of<std::vector<double>>()), "list<float>");
  EXPECT_EQ(type_hash(Type::Float), 0xa00a62a942b20165U);
  EXPECT_EQ(type_hash(type_of<Point>()), 0x6e5e550a800ab677U);

  // Another default, another type: a mission that leaves the field out would fly differently.
  Type wider = type_of<Waypoint>();
  wider.fields.at(1).fallback = 6.0;
  EXPECT_NE(wider, type_of<Waypoint>());
  EXPECT_NE(type_hash(wider), type_hash(type_of<Waypoint>()));
  Type deeper = type_of<Waypoint>();
  deeper.fields.at(0).type.fields.at(2).fallback = 1.0;
  EXPECT_NE(type_hash(deeper), type_hash(type_of<Waypoint>()));
}

TEST(Type, AFieldMaySayHowManyDecimalsAnotherRobotGets) {
  const Type depth = type_of<example::Depth>();
  EXPECT_EQ(depth.fields.at(0).decimals, 2);
  EXPECT_EQ(depth.fields.at(1).decimals, 0);
  EXPECT_EQ(depth.fields.at(2).decimals, std::nullopt);
  EXPECT_EQ(type_of<example::DeepLeg>().fields.at(0).decimals, 2) << "the base class's line";
  EXPECT_EQ(malformed(depth), "");
  EXPECT_EQ(described(depth),
            "example.Depth{metres:float.2=0.0,errors:optional<list<float>>.0=~,note:float=0.0}");

  Type other = depth;
  other.fields.at(0).decimals = 3;
  EXPECT_NE(other, depth);
  EXPECT_NE(type_hash(other), type_hash(depth));
  EXPECT_EQ(from_value<example::Depth>(Value{example::Depth{.metres = 1.23456}}).metres, 1.23456)
      << "on its own robot a value keeps every decimal";
}

TEST(Type, DecimalsAreOfAFieldThatHoldsFloats) {
  Type depth = type_of<example::Depth>();
  depth.fields.at(0).decimals = 16;
  EXPECT_EQ(malformed(depth), "decimals are 0 to 15, of a field that holds floats");
  const Type count = Type::structure(
      "example.Count",
      {{.name = "laps", .type = Type::Int, .fallback = std::int64_t{0}, .decimals = 2}});
  EXPECT_EQ(malformed(count), "decimals are 0 to 15, of a field that holds floats");
}

TEST(Type, ADefaultMayBeNotANumberOrAnything) {
  const Type fix = type_of<example::Fix2d>();
  EXPECT_EQ(fix, type_of<example::Fix2d>()) << "NaN differs from itself, the type does not";
  EXPECT_EQ(malformed(fix), "");
  EXPECT_EQ(type_hash(fix), type_hash(type_of<example::Fix2d>()));
  // A default that is another each time it is made is described once, and is one type.
  EXPECT_EQ(type_of<example::Ticket>(), type_of<example::Ticket>());
  EXPECT_EQ(type_of<example::Ticket>().fields.at(0).fallback, Value{1});
  // What a struct's own constructor throws is passed on as it is.
  EXPECT_THROW(type_of<example::Chart>(), std::runtime_error);
  // A default the enum's line does not list cannot be carried, and says where.
  try {
    type_of<example::Stride>();
    FAIL();
  } catch (const std::logic_error& error) {
    EXPECT_STREQ(error.what(),
                 "example.Stride: the default of field 'gait' holds a value that example.Gait does "
                 "not list. Give the field a default that its type can carry");
  }
}

// Two plugins' views of one struct, which differ in an int's width.
namespace narrow {
struct Lap {
  std::uint8_t count = 1;
};
POSEIDON_STRUCT(Lap, "example.Lap", count)
struct Laps {
  std::vector<Lap> each;
};
POSEIDON_STRUCT(Laps, "example.Laps", each)
}  // namespace narrow
namespace wide {
struct Lap {
  int count = 1;
};
POSEIDON_STRUCT(Lap, "example.Lap", count)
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
  EXPECT_EQ(coerce(lap, registry.types().at("example.Lap")), lap);
  EXPECT_EQ(coerce(laps, registry.types().at("example.Laps")), laps);
  // Each node's port still refuses what its own integer cannot hold.
  EXPECT_FALSE(coerce(laps, registry.nodes().at(0).ports.at(0).type));
  EXPECT_TRUE(coerce(lap, registry.nodes().at(1).ports.at(0).type));
}

TEST(Registry, KeepsOneDescriptionPerTypeName) {
  Registry registry;
  registry.add(node("Near", type_of<Waypoint>()));
  registry.add(node("Far", type_of<std::vector<Point>>()));
  ASSERT_EQ(registry.types().size(), 3);
  EXPECT_EQ(registry.types().at("example.Point"), type_of<Point>());
  EXPECT_TRUE(registry.types().contains("example.Gait"));

  // Another plugin's example.Point with other fields is refused, and leaves nothing behind.
  const Type flat =
      Type::structure("example.Point", {{"x", Type::Float, 0.0}, {"y", Type::Float, 0.0}});
  const auto refusal = [&registry](const Type& type) -> std::string {
    try {
      registry.add(node("Other", type));
    } catch (const std::invalid_argument& error) {
      return error.what();
    }
    return "taken";
  };
  const std::string clash = "type 'example.Point' is already registered, where ";
  EXPECT_EQ(refusal(flat), clash + "field 3 is 'z: float = 0.0', and this one has no field 3");
  // Another name, another type, another default or one field more is another type too.
  const auto with_z = [](const char* name, const Type& type, Value fallback) {
    Type point = type_of<Point>();
    point.fields.at(2) = {.name = name, .type = type, .fallback = std::move(fallback)};
    return point;
  };
  EXPECT_EQ(refusal(with_z("depth", Type::Float, 0.0)),
            clash + "field 3 is 'z: float = 0.0', not 'depth: float = 0.0'");
  EXPECT_EQ(refusal(with_z("z", Type::Int, 0)),
            clash + "field 3 is 'z: float = 0.0', not 'z: int = 0'");
  EXPECT_EQ(refusal(with_z("z", Type::Float, 10.0)),
            clash + "field 3 is 'z: float = 0.0', not 'z: float = 10.0'");
  Type more = type_of<Point>();
  more.fields.push_back({.name = "error", .type = Type::Float, .fallback = 0.0});
  EXPECT_EQ(refusal(more), clash + "there is no field 4, and this one has 'error: float = 0.0'");
  EXPECT_EQ(refusal(Type::enumeration("example.Point", {"North"})),
            clash + "it is a struct, not an enum");
  EXPECT_EQ(refusal(Type::enumeration("example.Gait", {"Transit", "Hover"})),
            "type 'example.Gait' is already registered, where symbol 2 is 'Survey', not 'Hover'");
  EXPECT_EQ(refusal(Type::enumeration("example.Gait", {"Transit"})),
            "type 'example.Gait' is already registered, where symbol 2 is 'Survey', and this one "
            "has no symbol 2");
  // Of two types that differ, the inner one is told.
  EXPECT_EQ(refusal(Type::structure("example.Waypoint",
                                    {{"at", flat, Value{Record{{"x", 0.0}, {"y", 0.0}}}}})),
            clash + "field 3 is 'z: float = 0.0', and this one has no field 3");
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
                                       .telemetry = {telemetry("example.fix", flat, "")},
                                       .commands = {},
                                       .make = make}),
               std::invalid_argument);
  EXPECT_TRUE(registry.ios().empty());
}

TEST(Text, IsUtf8WhereEveryCharacterIsOneOfUnicode) {
  for (const std::string text :
       {"", "auv 1", "Zo\xC3\xAB", "\xC2\x80", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80",
        "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"}) {
    EXPECT_TRUE(is_utf8(text)) << testing::PrintToString(text);
  }
  EXPECT_TRUE(is_utf8(std::string_view{"a\0b", 3}));
  for (const std::string text :
       {"Zo\xEB", "\x80", "\xC0\x80", "\xC1\xBF", "\xC3", "\xC3(", "\xE0\x9F\xBF", "\xE2\x82",
        "\xE2\x82(", "\xED\xA0\x80", "\xF0\x8F\xBF\xBF", "\xF0\x90\x80", "\xF4\x90\x80\x80",
        "\xF5\x80\x80\x80", "\xFF"}) {
    EXPECT_FALSE(is_utf8(text)) << testing::PrintToString(text);
  }
}
}  // namespace
