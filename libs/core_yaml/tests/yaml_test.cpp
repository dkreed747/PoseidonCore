#include "poseidon/core/yaml.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// A plugin's types, to write in a file.
namespace survey {
enum class Gait : std::uint8_t { Transit, Survey };
POSEIDON_ENUM(Gait, "survey.Gait", Transit, Survey)
struct Point {
  double x = 0;
  double y = 0;
  double z = 0;
};
POSEIDON_STRUCT(Point, "survey.Point", x, y, z)
struct Plan {
  std::vector<Point> route;
  Gait gait = Gait::Transit;
  poseidon::Duration dwell = std::chrono::seconds{30};
  std::optional<poseidon::Time> start;
  std::optional<poseidon::Id> owner;
};
POSEIDON_STRUCT(Plan, "survey.Plan", route, gait, dwell, start, owner)
}  // namespace survey

namespace {
using namespace poseidon;
using Floats = std::vector<double>;
// What a refusal ends with: the types a file can name, and what a port can be bound to.
const std::string kTypes =
    "bool, int, float, string, id, time, duration, optional<T>, list<T>, "
    "or a struct or enum that a plugin declares";
const std::string kInside =
    " inside a list or a map. A $key binds a whole port, not a field or an item of one. A string "
    "that starts with $ is written $$";

struct GoTo : Node {
  Status tick(TickContext& /*ctx*/) override { return Status::Success; }
};

// Composites plus one leaf with a port of every type. Nothing here is ticked.
std::string_view some(const Value& value) {
  return std::get<std::int64_t>(value) > 0 ? "" : "above zero";
}
Registry make_registry() {
  Registry registry;
  add_composites(registry);
  registry.add(NodeManifest{
      .name = "GoTo",
      .kind = Kind::Action,
      .description = "",
      .ports = {in("target", type_of<Floats>(), "x, y, z in metres"),
                in("speed", Type::Float, "m/s", 1.0),
                in("tries", Type::Int, "", std::int64_t{1}, some),
                in("note", Type::String, "", std::string{}), out("done", Type::Bool, ""),
                in("plan", type_of<std::optional<survey::Plan>>(), "")},
      .make = make<GoTo>});
  return registry;
}

constexpr std::string_view kSurvey = R"(# A hand-written mission, comments and all.
poseidon: 1
tree: survey
blackboard:
  arrived: bool
root:
  type: Sequence
  ports: { memory: false }
  children:
    - type: GoTo
      ports: { target: [10, 0, 5.5], speed: 2, tries: 3, note: "5", done: $arrived }
    - type: GoTo
      ports:
        target: []
        speed: 1.5
        note: $$5 a leg
        done: ~
)";

bool any_has(const std::vector<std::string>& errors, std::string_view text) {
  return std::ranges::any_of(errors,
                             [text](const std::string& error) { return error.contains(text); });
}

TEST(Yaml, AMissionFileBecomesADefinition) {
  const auto def = from_yaml(kSurvey);
  ASSERT_TRUE(def.has_value()) << def.error().front();
  EXPECT_EQ(def->name, "survey");
  EXPECT_EQ(def->keys.at("arrived"), Type::Bool);
  EXPECT_EQ(std::get<Value>(def->root.ports.at("memory")), Value{false});

  const auto& first = def->root.children.at(0).ports;
  EXPECT_EQ(std::get<Value>(first.at("target")), (Value{List{10, 0, 5.5}}));  // as written
  EXPECT_EQ(std::get<Value>(first.at("speed")), Value{std::int64_t{2}});  // the compiler widens it
  EXPECT_EQ(std::get<Value>(first.at("note")), Value{std::string{"5"}});  // quoted stays a string
  EXPECT_EQ(std::get<Ref>(first.at("done")).key, "arrived");

  const auto& second = def->root.children.at(1).ports;
  EXPECT_EQ(std::get<Value>(second.at("target")), Value{List{}});
  EXPECT_EQ(std::get<Value>(second.at("speed")), Value{1.5});
  EXPECT_EQ(std::get<Value>(second.at("note")), Value{std::string{"$5 a leg"}});
  EXPECT_TRUE(std::holds_alternative<Unbound>(second.at("done")));
}

TEST(Yaml, TheRoleIsThatOfTheTreeThatIsStarted) {
  const auto read = [](const std::string& fields) {
    return from_yaml("poseidon: 1\ntree: search\n" + fields + "\nroot: { type: Sequence }\n");
  };
  const auto def = read("role: scout");
  ASSERT_TRUE(def.has_value());
  EXPECT_EQ(def->role, "scout");
  EXPECT_TRUE(from_yaml(to_yaml(*def)) == def) << to_yaml(*def);
  EXPECT_EQ(read("")->role, "");
  const Registry registry = make_registry();
  TreeDef flown = from_yaml(kSurvey).value();
  flown.role = "scout";
  EXPECT_EQ(compile(expand(flown, {}, registry).value(), registry).value().role, "scout");
  const auto outer = from_yaml("poseidon: 1\ntree: outer\nroot: { type: survey }\n");
  EXPECT_EQ(expand(*outer, {{"survey", flown}}, registry).value().role, "");  // now it is a node

  const std::string refused =
      "line 3: the file has a bad 'role': it is 1 to 64 letters, digits, '_' and '-'";
  for (const std::string& bad :
       {std::string{"a b"}, std::string{"''"}, std::string{"~"}, std::string{"[scout]"},
        std::string{"sp\xe4her"}, std::string(65, 'x')}) {
    const auto none = read("role: " + bad);
    ASSERT_FALSE(none.has_value()) << bad;
    EXPECT_EQ(none.error(), std::vector{refused}) << bad;
  }
}

TEST(Yaml, OnlyTheMissionThatIsStartedSaysThatItWantsNoFallbackTree) {
  const auto read = [](const std::string& fields) {
    return from_yaml("poseidon: 1\ntree: search\n" + fields + "\nroot: { type: Sequence }\n");
  };
  const auto alone = read("fallback: none");
  ASSERT_TRUE(alone.has_value());
  EXPECT_FALSE(alone->wants_fallback);
  EXPECT_TRUE(from_yaml(to_yaml(*alone)) == alone) << to_yaml(*alone);
  EXPECT_TRUE(read("")->wants_fallback);
  EXPECT_FALSE(to_yaml(*read("")).contains("fallback"));

  const Registry registry = make_registry();
  TreeDef flown = from_yaml(kSurvey).value();
  flown.wants_fallback = false;
  EXPECT_FALSE(compile(expand(flown, {}, registry).value(), registry).value().wants_fallback);
  const auto outer = from_yaml("poseidon: 1\ntree: outer\nroot: { type: survey }\n");
  EXPECT_TRUE(expand(*outer, {{"survey", flown}}, registry).value().wants_fallback);

  for (const std::string bad : {"come-home.yaml", "~", "''", "false", "[none]", "{ none: 1 }"}) {
    const auto refused = read("fallback: " + bad);
    ASSERT_FALSE(refused.has_value()) << bad;
    EXPECT_EQ(refused.error(),
              std::vector<std::string>{"line 3: the file has a bad 'fallback': `none` is all it "
                                       "can say. The platform file names the fallback tree"})
        << bad;
  }
}

TEST(Yaml, AMissionRoundTripsAndStillCompiles) {
  const auto def = from_yaml(kSurvey);
  ASSERT_TRUE(def.has_value());
  const std::string saved = to_yaml(*def);
  const auto loaded = from_yaml(saved);
  ASSERT_TRUE(loaded.has_value()) << loaded.error().front();
  EXPECT_TRUE(*loaded == *def) << saved;

  const Registry registry = make_registry();
  const auto tree = compile(*loaded, registry);
  ASSERT_TRUE(tree.has_value()) << tree.error().front();
  EXPECT_EQ(tree->nodes.size(), 3);
}

// Every literal comes back with the type it left with, whatever its text looks like.
TEST(Yaml, LiteralsKeepTheirType) {
  const std::vector<Value> values{true,
                                  std::int64_t{-7},
                                  5.0,
                                  0.1,
                                  -2.5e-9,
                                  1e300,
                                  std::numeric_limits<double>::infinity(),
                                  std::string{},
                                  std::string{"5"},
                                  std::string{"true"},
                                  std::string{"$cash"},
                                  std::string{"two\nlines: \"quoted\" # not a comment"},
                                  List{},
                                  List{1, -0.5, 1e-7, "$x", true, List{2}},
                                  Record{},
                                  Record{{"at", Record{{"x", 1.5}}}, {"lap", Value{}}}};
  TreeDef def{.name = "literals", .keys = {}, .root = {.type = "Any", .ports = {}, .children = {}}};
  for (std::size_t index = 0; index < values.size(); ++index) {
    def.root.ports.emplace("p" + std::to_string(index), values.at(index));
  }
  const auto loaded = from_yaml(to_yaml(def));
  ASSERT_TRUE(loaded.has_value()) << loaded.error().front();
  for (std::size_t index = 0; index < values.size(); ++index) {
    const Binding& port = loaded->root.ports.at("p" + std::to_string(index));
    ASSERT_TRUE(std::holds_alternative<Value>(port)) << to_yaml(def);
    EXPECT_EQ(std::get<Value>(port), values.at(index)) << to_yaml(def);
  }
}

// What a client prints with to_text it can send back.
TEST(Yaml, ReadsTheTextOfAValueAsThatValue) {
  const Value deep = Record{{"words", List{"$k", "a", "$$k"}}, {"name", "$x"}};
  for (const Value& value : {Value{"$x"}, Value{"$$x"}, Value{"5"}, Value{"~"}, Value{2.0}, deep}) {
    EXPECT_EQ(binding_from_yaml(to_text(value)), Binding{value}) << to_text(value);
  }
}

TEST(Yaml, ABadFileNamesTheNodeAndTheLine) {
  const auto def = from_yaml(R"(poseidon: 1
tree: broken
root:
  type: Sequence
  children:
    - type: GoTo
      port: { speed: 2 }
    - type: Sequence
      children:
        - type: GoTo
          ports: { target: { x: $x }, note: [$note], plan: { [1, 2]: 3 } }
        - ports: { speed: 2 }
)");
  ASSERT_FALSE(def.has_value());
  EXPECT_EQ(def.error(),
            (std::vector<std::string>{
                "line 7: node (GoTo): has a bad field 'port'",
                "line 11: node (GoTo): port 'target' has $x" + kInside,
                "line 11: node (GoTo): port 'note' has $note" + kInside,
                "line 11: node (GoTo): port 'plan' has a field whose name is not a word",
                "line 12: node (): has no 'type'"}));
}

TEST(Yaml, AStructLiteralIsAMapAndItsPortsTypeReadsIt) {
  const Registry registry = make_registry();
  const auto def = from_yaml(R"(poseidon: 1
tree: plan
blackboard: { home: survey.Point, legs: list<survey.Plan>, since: optional<time> }
root:
  type: GoTo
  ports:
    target: [1, 2, 3]
    plan:
      route: [{ x: 60, y: 40 }, { z: 5 }]
      gait: Survey
      dwell: 90s
      start: 2026-12-16T05:19:17.5Z
      owner: 123e4567-e89b-12d3-a456-426614174000
)",
                             registry.types());
  ASSERT_TRUE(def.has_value()) << def.error().front();
  EXPECT_EQ(def->keys.at("home"), type_of<survey::Point>());
  EXPECT_EQ(def->keys.at("legs"), type_of<std::vector<survey::Plan>>());
  EXPECT_EQ(def->keys.at("since"), type_of<std::optional<Time>>());

  // The file holds the literal as written. compile holds it to the port's type: the fields a map
  // leaves out are the struct's C++ defaults, and the texts are a duration, a time and an id.
  const auto tree = compile(*def, registry);
  ASSERT_TRUE(tree.has_value()) << tree.error().front();
  const Value plan = std::get<Stored>(tree->nodes.at(0).ports.at(5)).value();
  EXPECT_EQ(to_text(plan),
            "{route: [{x: 60.0, y: 40.0, z: 0.0}, {x: 0.0, y: 0.0, z: 5.0}], "
            "gait: \"Survey\", dwell: 90s, start: 2026-12-16T05:19:17.5Z, "
            "owner: 123e4567-e89b-12d3-a456-426614174000}");
  EXPECT_EQ(from_value<std::optional<survey::Plan>>(plan).value_or(survey::Plan{}).dwell,
            std::chrono::seconds{90});

  // Written back, as written or as typed, it reads and compiles to the same.
  TreeDef typed = *def;
  typed.root.ports.at("plan") = plan;
  for (const TreeDef& saved : {*def, typed}) {
    const auto loaded = from_yaml(to_yaml(saved), registry.types());
    ASSERT_TRUE(loaded.has_value()) << loaded.error().front();
    EXPECT_TRUE(loaded->keys == def->keys) << to_yaml(saved);
    const auto again = compile(*loaded, registry);
    ASSERT_TRUE(again.has_value()) << again.error().front();
    EXPECT_EQ(std::get<Stored>(again->nodes.at(0).ports.at(5)).value(), plan) << to_yaml(saved);
  }
}

TEST(Yaml, ALiteralThatDoesNotFitNamesTheFieldAndWhatItHeld) {
  const auto refused = [](const std::string& plan) {
    const Registry registry = make_registry();
    const auto def = from_yaml(
        "poseidon: 1\ntree: plan\nroot: { type: GoTo, ports: { target: [], plan: " + plan + " } }");
    EXPECT_TRUE(def.has_value());
    const auto tree = compile(*def, registry);
    return tree ? "" : tree.error().front();
  };
  EXPECT_EQ(refused("{ route: [{ x: 1 }, { x: far }] }"),
            "node 1 (GoTo): port 'plan' field 'route[1].x' holds \"far\", not the float wanted");
  EXPECT_EQ(refused("{ gait: Jog }"),
            "node 1 (GoTo): port 'plan' field 'gait' holds \"Jog\", not one of survey.Gait: "
            "Transit, Survey");
  EXPECT_EQ(
      refused("{ dwell: 90 }"),
      "node 1 (GoTo): port 'plan' field 'dwell' holds an int, not a duration such as 90s: a whole "
      "count and ns, us, ms, s, min or h");
  EXPECT_EQ(
      refused("{ dwell: 1.5 minutes }"),
      "node 1 (GoTo): port 'plan' field 'dwell' holds \"1.5 minutes\", not a duration such as "
      "90s: a whole count and ns, us, ms, s, min or h");
  EXPECT_EQ(refused("{ rout: [] }"),
            "node 1 (GoTo): port 'plan' holds a field 'rout', not one of survey.Plan: route, gait, "
            "dwell, start, owner");
  EXPECT_EQ(refused("{ gait: Survey, gait: Transit }"),
            "node 1 (GoTo): port 'plan' holds field 'gait' twice");
  EXPECT_EQ(
      refused("[1, 2]"),
      "node 1 (GoTo): port 'plan' holds a list, not the survey.Plan wanted: its fields are route, "
      "gait, dwell, start, owner");
  EXPECT_EQ(refused("{ start: ~, owner: ~ }"), "");

  // A value nested without end is refused, not read until the stack runs out. So is a list that
  // holds itself.
  const auto read = [](const std::string& target) {
    return from_yaml("poseidon: 1\ntree: deep\nroot: { type: GoTo, ports: { target: " + target +
                     " } }");
  };
  const std::vector<std::string> too_deep{"a value is more than 100 deep"};
  EXPECT_TRUE(read(std::string(kMaxDepth, '[') + std::string(kMaxDepth, ']')).has_value());
  EXPECT_EQ(read(std::string(kMaxDepth + 1, '[') + std::string(kMaxDepth + 1, ']')).error(),
            too_deep);
  EXPECT_EQ(read("&again [*again]").error(), too_deep);
}

TEST(Yaml, AWholeNumberIsDecimal) {
  const auto def = from_yaml(
      "poseidon: 1\ntree: zeros\nroot: { type: GoTo, ports: { speed: 010, "
      "target: [010, +020, -05, 0x10, 0o17, 1e1] } }");
  ASSERT_TRUE(def.has_value()) << def.error().front();
  EXPECT_EQ(std::get<Value>(def->root.ports.at("speed")), Value{std::int64_t{10}});
  EXPECT_EQ(
      std::get<Value>(def->root.ports.at("target")),
      (Value{List{std::int64_t{10}, std::int64_t{20}, std::int64_t{-5}, "0x10", "0o17", 10.0}}));
}

TEST(Yaml, ATypeIsNamedAsTheCatalogNamesIt) {
  const Registry registry = make_registry();
  for (const char* name : {"bool", "int", "float", "string", "id", "time", "duration",
                           "list<float>", "optional<list<list<survey.Gait>>>", "survey.Plan"}) {
    const auto def = from_yaml(
        std::format("poseidon: 1\ntree: keys\nblackboard: {{ key: {} }}\nroot: {{ type: GoTo }}",
                    name),
        registry.types());
    ASSERT_TRUE(def.has_value()) << name << ": " << def.error().front();
    EXPECT_EQ(type_name(def->keys.at("key")), name);
    EXPECT_TRUE(to_yaml(*def).contains(std::format("key: {}", name))) << to_yaml(*def);
  }
  for (const char* name :
       {"vec", "list", "list<>", "list<float", "listfloat>", "optional<optional<int>>",
        "survey.Plane", "Survey.Plan", "list<survey.Plan> ", "[float]"}) {
    const auto def = from_yaml(
        std::format(
            "poseidon: 1\ntree: keys\nblackboard: {{ key: \"{}\" }}\nroot: {{ type: GoTo }}", name),
        registry.types());
    ASSERT_FALSE(def.has_value()) << name;
    EXPECT_EQ(def.error().front(),
              name == std::string{"vec"}
                  ? "line 3: key 'key' needs a type: `vec` is now written list<float>"
                  : std::format("line 3: key 'key' needs a type, which '{}' is not: {}: {}", name,
                                kTypes, "survey.Gait, survey.Plan, survey.Point"))
        << name;
  }
  // A plugin's type is not known to a reader that was not given the type table.
  EXPECT_FALSE(
      from_yaml("poseidon: 1\ntree: keys\nblackboard: { key: survey.Plan }\nroot: { type: GoTo }"));
}

// The parser counts nodes the way the compiler does, so both name the same node.
TEST(Yaml, AWellFormedFileCanStillFailToCompile) {
  const auto def = from_yaml(R"(poseidon: 1
tree: typo
root:
  type: Sequence
  children:
    - { type: GoTo, ports: { target: [1, 2, 3] } }
    - { type: GoTo, ports: { target: north } }
    - { type: Warp }
)");
  ASSERT_TRUE(def.has_value());
  const Registry registry = make_registry();
  const auto tree = compile(*def, registry);
  ASSERT_FALSE(tree.has_value());
  EXPECT_EQ(tree.error(),
            (std::vector<std::string>{
                "node 3 (GoTo): port 'target' holds \"north\", not the list<float> wanted",
                "node 4 (Warp): unknown node type"}));
}

TEST(Yaml, AFileThatIsNotAMissionIsRejected) {
  const auto syntax = from_yaml("root: { type: [ }");
  ASSERT_FALSE(syntax.has_value());
  EXPECT_TRUE(any_has(syntax.error(), "line 1"));

  const auto empty = from_yaml("");
  ASSERT_FALSE(empty.has_value());
  EXPECT_EQ(empty.error(), std::vector<std::string>{"the file is not a map"});

  const auto fields = from_yaml("poseidon: 2\nblackboard: { leg: number }\nroot: GoTo\nextra: 1\n");
  ASSERT_FALSE(fields.has_value());
  EXPECT_EQ(fields.error(),
            (std::vector<std::string>{
                "line 1: the file is not format 1, the one this Core reads",
                "line 2: key 'leg' needs a type, which 'number' is not: " + kTypes,
                "line 3: node (): is not a map", "line 4: the file has a bad field 'extra'",
                "line 1: the file has no 'tree'"}));
}

// What an API client could send: each is refused, and quickly.
TEST(Yaml, AFileThatWouldCostTooMuchIsRefused) {
  // 600 bytes whose aliases repeat one node 4^9 times over.
  std::string bomb = "poseidon: 1\ntree: bomb\nlevels:\n  - &l0 { type: GoTo }\n";
  for (int level = 1; level < 10; ++level) {
    bomb += std::format("  - &l{0} {{ type: Sequence, children: [*l{1}, *l{1}, *l{1}, *l{1}] }}\n",
                        level, level - 1);
  }
  const auto nodes = from_yaml(bomb + "root: *l9\n");
  ASSERT_FALSE(nodes.has_value());
  EXPECT_TRUE(any_has(nodes.error(), "more than 10000 nodes"));
  const auto endless =
      from_yaml("poseidon: 1\ntree: loop\nroot: &a { type: Retry, children: [*a] }");
  ASSERT_FALSE(endless.has_value());
  EXPECT_TRUE(any_has(endless.error(), "more than 100 deep"));

  // The same trick with values instead of nodes: one 1000 number list in the port of 2000 nodes.
  std::string wide = "poseidon: 1\ntree: wide\nlist: &list [0";
  for (int item = 1; item < 1000; ++item) {
    wide += ", 0";
  }
  wide += "]\nroot:\n  type: Sequence\n  children:\n";
  for (int leg = 0; leg < 2000; ++leg) {
    wide += "    - { type: GoTo, ports: { target: *list } }\n";
  }
  const auto values = from_yaml(wide);
  ASSERT_FALSE(values.has_value());
  EXPECT_TRUE(any_has(values.error(), "more than 1048576 bytes"));

  // And with text: a long string in the ports of 100 nodes, a long type, a long name in 100 errors.
  const std::string lengthy(30'000, 'x');
  const auto refused = [](const std::string& start, const std::string& again) {
    std::string file = "poseidon: 1\ntree: long\n" + start;
    for (int time = 0; time < 100; ++time) {
      file += again;
    }
    return from_yaml(file).error();
  };
  const std::string root = "root:\n  type: Sequence\n  children:\n";
  EXPECT_TRUE(any_has(
      refused(root + "    - &n { type: GoTo, ports: { p: " + lengthy + " } }\n", "    - *n\n"),
      "more than 1048576 bytes"));
  EXPECT_TRUE(
      any_has(refused(root + "    - { type: " + lengthy + " }\n", ""), "longer than 200 bytes"));
  EXPECT_TRUE(
      any_has(refused(root + "    - &n { type: GoTo, ? " + lengthy + " : 1 }\n", "    - *n\n"),
              "more than 1048576 bytes"));

  EXPECT_TRUE(any_has(from_yaml(std::string(2'000'000, '#')).error(), "larger than"));
  const auto second = from_yaml(std::string{kSurvey} + "---\ntree: ignored\n");
  ASSERT_FALSE(second.has_value());
  EXPECT_TRUE(any_has(second.error(), "a second document"));
  EXPECT_FALSE(io_settings_from_yaml("sim: {}\n---\nradio: {}\n").has_value());

  const auto twice = from_yaml("poseidon: 1\ntree: one\ntree: two\nroot: { type: GoTo }\n");
  ASSERT_FALSE(twice.has_value());
  EXPECT_EQ(twice.error(), std::vector<std::string>{"line 3: the file has 'tree' twice"});
}

constexpr std::string_view kLeg = R"(poseidon: 1
tree: Leg
role: leg
interface:
  outputs: { done: bool }
  inputs:
    target: list<float>
    speed: { type: float, default: 2, description: "m/s" }
blackboard: { halfway: bool }
root:
  type: Sequence
  children:
    - { type: GoTo, ports: { target: $target, speed: $speed, done: $halfway } }
    - { type: GoTo, ports: { target: $target, done: $done } }
)";
constexpr std::string_view kLap = R"(poseidon: 1
tree: Lap
interface: { inputs: { far: list<float> } }
root:
  type: Sequence
  children:
    - { type: Leg, ports: { target: $far, speed: 3 } }
    - { type: Leg, ports: { target: [0, 0, 0] } }
)";

// The library a storage layer would hand over: these texts, by tree name.
Library library_of(const std::vector<std::string_view>& texts) {
  Library library;
  for (const std::string_view text : texts) {
    const auto tree = from_yaml(text);
    EXPECT_TRUE(tree.has_value()) << tree.error().front();
    library.emplace(tree->name, *tree);
  }
  return library;
}

// expand, then compile: every error of the first, or else of the second.
std::vector<std::string> errors_of(std::string_view mission, const Library& library) {
  const Registry registry = make_registry();
  const auto def = from_yaml("poseidon: 1\ntree: test\n" + std::string{mission});
  EXPECT_TRUE(def.has_value()) << def.error().front();
  const auto whole = expand(*def, library, registry);
  if (!whole) {
    return whole.error();
  }
  const auto tree = compile(*whole, registry);
  return tree ? std::vector<std::string>{} : tree.error();
}

TEST(Subtree, ASubtreeFileHasAnInterfaceAndRoundTrips) {
  const auto leg = from_yaml(kLeg);
  ASSERT_TRUE(leg.has_value()) << leg.error().front();
  EXPECT_TRUE(leg->interface == (std::vector<Port>{in("target", type_of<Floats>(), ""),
                                                   in("speed", Type::Float, "m/s", 2.0),
                                                   out("done", Type::Bool, "")}));
  const auto loaded = from_yaml(to_yaml(*leg));
  ASSERT_TRUE(loaded.has_value()) << loaded.error().front();
  EXPECT_TRUE(*loaded == *leg) << to_yaml(*leg);
  EXPECT_EQ(leg->role, "leg");
  EXPECT_TRUE(from_yaml(kSurvey)->interface.empty());

  const auto bad = from_yaml(R"(poseidon: 1
tree: bad
kind: tree
interface:
  inputs: { speed: { type: float, default: fast }, far: polygon, twice: int, near: { units: m } }
  outputs: { twice: int, done: { type: bool, default: true } }
  returns: {}
root: { type: GoTo }
)");
  ASSERT_FALSE(bad.has_value());
  EXPECT_EQ(bad.error(), (std::vector<std::string>{
                             "line 3: the file has a bad field 'kind'",
                             "line 5: port 'speed' default holds \"fast\", not the float wanted",
                             "line 5: port 'far' needs a type, which 'polygon' is not: " + kTypes,
                             "line 5: port 'near' has a bad field 'units'",
                             "line 5: port 'near' needs a type: " + kTypes,
                             "line 6: port 'twice' is both an input and an output",
                             "line 6: port 'done' has a bad field 'default'",
                             "line 7: interface has a bad field 'returns'"}));
}

// A subtree used inside a subtree: every use is a node, above the nodes of its file. Each use of
// Leg has its own private key. The role stays the mission's, not that of Leg.
TEST(Subtree, AMissionIsExpandedWithTheNodesOfItsSubtreesBelowTheirUses) {
  const Registry registry = make_registry();
  const auto mission = from_yaml(R"(poseidon: 1
tree: laps
role: scout
blackboard: { home: bool }
root:
  type: Sequence
  children:
    - { type: Lap, ports: { far: [10, 0, 5] } }
    - { type: Leg, id: 7, ports: { target: [1, 1, 1], done: $home } }
)");
  ASSERT_TRUE(mission.has_value()) << mission.error().front();
  const auto whole = expand(*mission, library_of({kLeg, kLap}), registry);
  ASSERT_TRUE(whole.has_value()) << whole.error().front();
  const auto tree = compile(*whole, registry);
  ASSERT_TRUE(tree.has_value()) << tree.error().front();
  EXPECT_EQ(tree->role, "scout");
  std::vector<std::string> nodes;
  for (const Tree::Node& node : tree->nodes) {
    nodes.push_back(node.path + " " + node.type);
  }
  EXPECT_EQ(nodes, (std::vector<std::string>{
                       "8 Sequence", "9 Lap", "9/1 Sequence", "9/2 Leg", "9/2/1 Sequence",
                       "9/2/2 GoTo", "9/2/3 GoTo", "9/3 Leg", "9/3/1 Sequence", "9/3/2 GoTo",
                       "9/3/3 GoTo", "7 Leg", "7/1 Sequence", "7/2 GoTo", "7/3 GoTo"}));
  EXPECT_TRUE(to_yaml(*whole).contains(" id: 9/2/3\n")) << to_yaml(*whole);
  std::vector<std::string> keys;
  for (const auto& entry : whole->keys) {
    keys.push_back(entry.first);
  }
  EXPECT_EQ(keys, (std::vector<std::string>{"Leg#7.halfway", "Leg#9/2.halfway", "Leg#9/3.halfway",
                                            "home"}));
  // A literal that passed through a subtree's port is in the port's type: floats.
  const NodeDef& lap = whole->root.children.at(0);
  const NodeDef& leg = lap.children.at(0).children.at(0);
  EXPECT_TRUE(leg.ports.at("target") == (Binding{List{10.0, 0.0, 5.0}}));
  const NodeDef& first = leg.children.at(0).children.at(0);
  EXPECT_TRUE(first.ports == (decltype(first.ports){{"target", List{10.0, 0.0, 5.0}},
                                                    {"speed", 3.0},
                                                    {"done", Ref{"Leg#9/2.halfway"}}}));
}

// The ids that a file gives stay, and a node without one gets the next above the largest.
TEST(Yaml, ANodeHasTheIdItsFileGivesItOrTheNext) {
  const auto def = from_yaml(
      "poseidon: 1\ntree: ids\nroot:\n  type: Sequence\n  id: 3\n  children:\n"
      "    - { type: GoTo }\n    - { type: GoTo, id: 1 }\n    - { type: GoTo }\n");
  ASSERT_TRUE(def.has_value()) << def.error().front();
  const std::vector<NodeDef>& legs = def->root.children;
  EXPECT_EQ((std::vector{def->root.id, legs[0].id, legs[1].id, legs[2].id}),
            (std::vector<std::uint32_t>{3, 4, 1, 5}));
  EXPECT_TRUE(*from_yaml(to_yaml(*def)) == *def) << to_yaml(*def);

  const auto bad = from_yaml(
      "poseidon: 1\ntree: ids\nroot:\n  type: Sequence\n  id: 3\n  children:\n"
      "    - { type: GoTo }\n    - { type: GoTo, id: 0 }\n    - { type: GoTo, id: one }\n"
      "    - { type: GoTo, id: 1000000001 }\n    - { type: GoTo, id: 0x10 }\n");
  ASSERT_FALSE(bad.has_value());
  const std::string range = "node (GoTo): its id is not a whole number from 1 to 1000000000";
  EXPECT_EQ(bad.error(), (std::vector<std::string>{"line 8: " + range, "line 9: " + range,
                                                   "line 10: " + range, "line 11: " + range}));
  const auto full = from_yaml(
      "poseidon: 1\ntree: ids\nroot:\n  type: Sequence\n  id: 1000000000\n"
      "  children: [{ type: GoTo }]\n");
  ASSERT_FALSE(full.has_value());
  EXPECT_TRUE(full.error().front().contains("a node without an id gets the next above"));
  // A node copied with its id.
  const auto copied = from_yaml(
      "poseidon: 1\ntree: ids\nroot:\n  type: Sequence\n  children:\n"
      "    - { type: GoTo, id: 2 }\n    - { type: GoTo, id: 2 }\n");
  ASSERT_FALSE(copied.has_value());
  EXPECT_EQ(copied.error(), std::vector<std::string>{
                                "line 7: node (GoTo): id 2 is also on line 6. Leave the id out "
                                "of the new one"});
}

// A file from before node ids, whose `kind` says what its interface does.
TEST(Yaml, AFileWithAKindIsReadAsTheSameFileWithoutIt) {
  std::string old{kLap};
  old.insert(old.find("interface"), "kind: subtree\n");
  EXPECT_TRUE(from_yaml(old).value() == from_yaml(kLap).value());
}

TEST(Subtree, ANameOfAPortOrAKeyIsPlain) {
  const auto refused = [](const std::string& written) {
    const auto def = from_yaml("poseidon: 1\ntree: t\n" + written + "\nroot: { type: GoTo }\n");
    return def ? std::vector<std::string>{} : def.error();
  };
  using Errors = std::vector<std::string>;
  const std::string rule =
      "line 3: a port or key has a bad name: it is 1 to 64 letters, digits, '_', '-' and '.'";
  for (const std::string name :
       {R"("a\nauv1: stopped")", R"("a\x1b[2J")", R"("a\u202e")", "a b", "'a#b'", "''"}) {
    EXPECT_EQ(refused("interface: { inputs: { " + name + ": bool } }"), Errors{rule}) << name;
    EXPECT_EQ(refused("interface: { outputs: { " + name + ": bool } }"), Errors{rule}) << name;
    EXPECT_EQ(refused("blackboard: { " + name + ": bool }"), Errors{rule}) << name;
  }
  EXPECT_EQ(refused("blackboard: { Leg_2-b.c: bool }"), Errors{});
  EXPECT_EQ(refused("blackboard: { " + std::string(64, 'k') + ": bool }"), Errors{});
  EXPECT_EQ(refused("blackboard: { " + std::string(65, 'k') + ": bool }"), Errors{rule});
  EXPECT_EQ(refused("blackboard: { a b: bool, a b: bool }"), (Errors{rule, rule}));

  const std::string plain = rule.substr(rule.find(':'));
  EXPECT_EQ(refused("interface:\n  inputs:\n    my area:\n      type: float\n    a b:\n\n"
                    "blackboard:\n  peer.a.b:\n    float"),
            (Errors{"line 5" + plain, "line 7" + plain,
                    "line 10: key 'peer.a.b' starts with 'peer.', which names a key of another "
                    "robot"}));
}

TEST(Subtree, AWrongUseNamesTheNode) {
  const Library library =
      library_of({kLeg, kLap, kSurvey, "poseidon: 1\ntree: Ping\nroot: { type: Pong }\n",
                  "poseidon: 1\ntree: Pong\nroot: { type: Ping }\n",
                  "poseidon: 1\ntree: Peek\nroot: { type: GoTo, ports: { done: $home } }\n"});
  EXPECT_EQ(
      errors_of(R"(blackboard: { home: bool, name: string }
root:
  type: Sequence
  children:
    - { type: Leg, ports: { target: north, done: true, sped: 1 } }
    - { type: Leg, ports: { speed: $name } }
    - { type: Leg, ports: { target: [1, 2, 3] }, children: [{ type: GoTo }] }
    - { type: Ping }
    - { type: Peek }
)",
                library),
      (std::vector<std::string>{
          "node 2 (Leg): no port 'sped', only: target, speed, done",
          "node 2 (Leg): port 'target' holds \"north\", not the list<float> wanted",
          "node 2 (Leg): port 'done' is an output and cannot take a literal",
          "node 3 (Leg): port 'target' is required",
          "node 3 (Leg): port 'speed' is a float but key 'name' is a string",
          "node 4 (Leg): is a subtree and takes no children",
          "node 6/1/1 (Ping): uses itself, or is too many subtrees down",
          "node 7/1 (GoTo): port 'done' needs key 'home', which subtree Peek does not have"}));
  // What expand cannot see, compile does, at the node inside the subtree.
  EXPECT_EQ(errors_of("root: { type: Leg, ports: { target: [1, 2, 3], speed: $name } }\n", library),
            std::vector<std::string>{
                "node 1/2 (GoTo): port 'speed' needs key 'name', which nothing declares"});
  EXPECT_EQ(errors_of("root: { type: Leg, ports: { target: [1, 2, 3] } }\n", {}),
            std::vector<std::string>{"node 1 (Leg): unknown node type"});
  EXPECT_EQ(errors_of("root: { type: Sequence, children: [{ type: Fallback }] }\n",
                      library_of({"poseidon: 1\ntree: Fallback\nroot: {type: GoTo}\n"})),
            std::vector<std::string>{"node 2 (Fallback): is both a node type and a saved tree"});
  EXPECT_EQ(errors_of("root: { type: Leg, ports: { target: [1, 2, 3], done: $Leg#1.halfway } }\n",
                      library),
            std::vector<std::string>{
                "node 1 (Leg): port 'done' needs key 'Leg#1.halfway', which the mission does not "
                "have"});
  EXPECT_EQ(
      errors_of("root: { type: Both }\n",
                library_of({"poseidon: 1\ntree: Both\ninterface: { outputs: { k: bool } }\n"
                            "blackboard: { k: bool }\nroot: { type: Sequence }\n"})),
      std::vector<std::string>{"node 1 (Both): key 'k' is also a port, or a key of the mission"});
}

TEST(Mission, NoKeyOrPortHasTheNameOfAnotherRobotsKey) {
  const auto refused = from_yaml(R"(poseidon: 1
tree: Try
interface: { inputs: { peer.scout.a: float }, outputs: { peer.b: float } }
blackboard: { peer.scout.c: float }
root: { type: Sequence }
)");
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(
      refused.error(),
      (std::vector<std::string>{
          "line 3: port 'peer.scout.a' starts with 'peer.', which names a key of another robot",
          "line 3: port 'peer.b' starts with 'peer.', which names a key of another robot",
          "line 4: key 'peer.scout.c' starts with 'peer.', which names a key of another robot"}));
}

// The operator knows the input, not the nodes that it is passed on to.
TEST(Mission, ANodeThatRefusesAnArgumentNamesTheInput) {
  const Library library = library_of({R"(poseidon: 1
tree: Try
interface: { inputs: { times: int } }
root: { type: GoTo, ports: { target: [], tries: $times } }
)"});
  const auto mission = from_yaml(R"(poseidon: 1
tree: patrol
interface:
  inputs:
    runs: { type: int, default: 0 }
    far: optional<list<float>>
    on: { type: bool, default: true }
root:
  type: Sequence
  children:
    - { type: Try, ports: { times: $runs } }
    - { type: GoTo, ports: { target: $far } }
    - { type: Try, ports: { times: $on } }
)");
  ASSERT_TRUE(mission.has_value()) << mission.error().front();
  EXPECT_EQ(expand(*mission, library, make_registry()).error(),
            (std::vector<std::string>{
                "node 2/1 (GoTo): port 'tries' must be above zero (input 'runs')",
                "node 3 (GoTo): port 'target' is required (input 'far')",
                "node 4 (Try): port 'times' holds a bool, not the int wanted (input 'on')"}));
}

// A start is held to the mission's interface as a use is to a subtree's.
TEST(Mission, AStartGivesItsInputsTheirValues) {
  const Registry registry = make_registry();
  const Library library = library_of({kLeg, kLap});
  const TreeDef leg = *from_yaml(kLeg);
  const auto refused = [&](const Arguments& arguments) {
    return expand(leg, library, registry, arguments).error();
  };
  const Value there = List{1.0, 2.0, 3.0};
  using Errors = std::vector<std::string>;
  EXPECT_EQ(refused({}),
            Errors{"input 'target' is required: it holds nothing, not the list<float> wanted"});
  EXPECT_EQ(refused({{"done", true}, {"sped", 1.0}, {"target", "north"}}),
            (Errors{"no input 'done', 'sped', only: target, speed",
                    "input 'target' holds \"north\", not the list<float> wanted"}));

  const auto with_default = expand(leg, library, registry, {{"target", there}});
  ASSERT_TRUE(with_default.has_value()) << with_default.error().front();
  EXPECT_TRUE(with_default->interface.empty());
  EXPECT_TRUE(compile(*with_default, registry).has_value());
  const NodeDef& first = with_default->root.children.at(0);
  EXPECT_TRUE(first.ports.at("target") == Binding{there});
  EXPECT_TRUE(first.ports.at("speed") == Binding{Value{2.0}});
  EXPECT_TRUE(first.ports.at("done") == Binding{Ref{"halfway"}});  // the mission's own key
  // What the mission shows is a key of its own too, so that a node of it can read it.
  const TreeDef shows = *from_yaml(R"(poseidon: 1
tree: shows
interface: { outputs: { seen: bool } }
root:
  type: Sequence
  children:
    - { type: GoTo, ports: { target: [], done: $seen } }
    - { type: Sequence, ports: { memory: $seen }, children: [{ type: GoTo, ports: { target: [] } }] }
)");
  const auto seen = expand(shows, library, registry);
  ASSERT_TRUE(seen.has_value()) << seen.error().front();
  EXPECT_TRUE(seen->keys.at("#seen") == Type{Type::Bool});
  EXPECT_TRUE(seen->root.children.at(1).ports.at("memory") == Binding{Ref{"#seen"}});
  EXPECT_TRUE(compile(*seen, registry).has_value());
  // A whole number is a float here, as everywhere.
  const auto fast = expand(leg, library, registry, {{"target", there}, {"speed", std::int64_t{3}}});
  EXPECT_TRUE(fast->root.children.at(0).ports.at("speed") == Binding{Value{3.0}});

  // An argument goes on into the subtrees of the mission.
  const auto lap = expand(*from_yaml(kLap), library, registry, {{"far", there}});
  ASSERT_TRUE(lap.has_value()) << lap.error().front();
  const NodeDef& leg_of_lap = lap->root.children.at(0).children.at(0).children.at(0);
  EXPECT_TRUE(leg_of_lap.ports.at("target") == Binding{there});
}

TEST(Mission, BeforeAStartItsInputsStayAsTheyAreWritten) {
  Registry registry = make_registry();
  registry.add(IoManifest{.name = "Sonar",  // a world key of another type with an input's name
                          .description = "",
                          .telemetry = {telemetry("far", Type::Bool, "")},
                          .commands = {},
                          .make = [](Ingest&, const Settings&) { return std::unique_ptr<Io>{}; }});
  const auto lap = outline(*from_yaml(kLap), library_of({kLeg, kLap}), registry);
  ASSERT_TRUE(lap.has_value()) << lap.error().front();
  const NodeDef& leg = lap->root.children.at(0);
  EXPECT_TRUE(leg.ports.at("target") == Binding{Ref{"far"}});
  EXPECT_TRUE(leg.children.at(0).children.at(0).ports.at("target") == Binding{Ref{"far"}});
  EXPECT_TRUE(leg.children.at(0).children.at(0).ports.at("speed") == Binding{Value{3.0}});
}

// The value of a use's input, two subtrees down: what the use says, or else the default of the port
// that takes it in the end. `~` still says nothing, and an output is never written unasked.
TEST(Subtree, AnInputLeftOutLeavesThePortItIsPassedToLeftOut) {
  const Library library = library_of({R"(poseidon: 1
tree: Go
interface: { inputs: { speed: optional<float>, target: optional<list<float>>, end: optional<bool> } }
root: { type: Dash, ports: { speed: $speed, target: $target, end: $end } }
)",
                                      R"(poseidon: 1
tree: Trip
interface: { inputs: { speed: optional<float> } }
root: { type: Go, ports: { speed: $speed, target: [1, 2, 3] } }
)",
                                      R"(poseidon: 1
tree: Typo
interface: { inputs: { speed: optional<float> } }
root: { type: Go, ports: { target: [1, 2, 3], sped: $speed } }
)",
                                      R"(poseidon: 1
tree: Back
interface: { outputs: { speed: float } }
root: { type: Dash, ports: { target: [1, 2, 3], speed: $speed } }
)"});
  Registry registry = make_registry();
  registry.add(
      NodeManifest{.name = "Dash",
                   .kind = Kind::Action,
                   .description = "",
                   .ports = {in("target", type_of<Floats>(), ""), in("speed", Type::Float, "", 1.0),
                             out("end", Type::Bool, "", Ref{"example.end"})},
                   .make = make<GoTo>});
  registry.add(IoManifest{.name = "Lamp",
                          .description = "",
                          .telemetry = {},
                          .commands = {{"example.end", Type::Bool, "", 1.0}},
                          .make = [](Ingest&, const Settings&) { return std::unique_ptr<Io>{}; }});
  const auto flown = [&](const std::string& root) {
    const auto def = from_yaml("poseidon: 1\ntree: test\nroot: " + root);
    auto whole = expand(*def, library, registry);
    return whole ? compile(*whole, registry) : std::unexpected{std::move(whole.error())};
  };
  const auto speed = [&](const std::string& root) {
    const auto tree = flown(root);
    EXPECT_TRUE(tree.has_value()) << root << ": " << tree.error().front();
    return tree ? std::get<Stored>(tree->nodes.at(2).ports.at(1)).value() : Value{};
  };
  EXPECT_EQ(speed("{ type: Trip }"), Value{1.0});
  EXPECT_EQ(speed("{ type: Trip, ports: { speed: 3 } }"), Value{3.0});

  const auto left_out = flown("{ type: Trip }");
  ASSERT_TRUE(left_out.has_value());
  EXPECT_TRUE(std::holds_alternative<Unbound>(left_out->nodes.at(2).ports.at(2)));

  using Errors = std::vector<std::string>;
  EXPECT_EQ(flown("{ type: Trip, ports: { speed: ~ } }").error(),
            Errors{"node 1/1/1 (Dash): port 'speed' is required"});
  EXPECT_EQ(flown("{ type: Go }").error(), Errors{"node 1/1 (Dash): port 'target' is required"});
  EXPECT_EQ(flown("{ type: Typo }").error(),
            Errors{"node 1/1 (Go): no port 'sped', only: speed, target, end"});
  EXPECT_EQ(flown("{ type: Back }").error(),
            Errors{"key 'Back#1.speed' is read but never written"});
}

TEST(Subtree, ReadsItsOwnOutputWhereTheUseLeavesItOut) {
  const Registry registry = make_registry();
  const Library library = library_of({R"(poseidon: 1
tree: Shows
interface: { outputs: { seen: bool, told: bool } }
root:
  type: Sequence
  children:
    - { type: GoTo, ports: { target: [], done: $seen } }
    - { type: GoTo, ports: { target: [], done: $told } }
    - { type: Sequence, ports: { memory: $seen }, children: [{ type: GoTo, ports: { target: [] } }] }
)"});
  for (const char* use : {"{ type: Shows }", "{ type: Shows, ports: { seen: ~ } }"}) {
    const auto mission =
        expand(*from_yaml(std::string{"poseidon: 1\ntree: trip\nroot: "} + use), library, registry);
    ASSERT_TRUE(mission.has_value()) << mission.error().front();
    EXPECT_TRUE(compile(*mission, registry).has_value());
    ASSERT_EQ(mission->keys.size(), 1);
    const Binding seen = Ref{mission->keys.begin()->first};
    const auto& nodes = mission->root.children.at(0).children;
    EXPECT_TRUE(nodes.at(0).ports.at("done") == seen);
    EXPECT_TRUE(nodes.at(1).ports.at("done") == Binding{Unbound{}});
    EXPECT_TRUE(nodes.at(2).ports.at("memory") == seen);
  }
}

// Fourteen subtrees, each using the next twice, is 2^14 nodes from a handful of small files.
TEST(Subtree, AMissionThatExpandsTooFarIsRefused) {
  Library library = library_of({"poseidon: 1\ntree: S0\nroot: { type: GoTo }\n"});
  for (int level = 1; level < 15; ++level) {
    const auto tree = from_yaml(
        std::format("poseidon: 1\ntree: S{0}\n"
                    "root: {{ type: Sequence, children: [{{ type: S{1} }}, {{ type: S{1} }}] }}\n",
                    level, level - 1));
    library.emplace(tree->name, *tree);
  }
  EXPECT_EQ(
      errors_of("root: { type: S14 }\n", library),
      std::vector<std::string>{"the mission has more than 10000 nodes, or is more than 100 deep"});

  // A use that is refused makes no node, and still counts: 30 * 30 * 30 of them here.
  for (const auto& [name, used] : {std::pair{"R0", "R0"}, {"R1", "R0"}, {"R2", "R1"}}) {
    std::string text = std::format("poseidon: 1\ntree: {}\n", name);
    text += "root:\n  type: Sequence\n  children:\n";
    for (int use = 0; use < 30; ++use) {
      text += std::format("    - {{ type: {} }}\n", used);
    }
    library.emplace(name, *from_yaml(text));
  }
  const std::vector<std::string> refused = errors_of("root: { type: R2 }\n", library);
  EXPECT_LT(refused.size(), kMaxNodes);
  EXPECT_TRUE(any_has(refused, "more than 10000 nodes"));
}

TEST(Yaml, APlatformFileBecomesSettingsPerIo) {
  const auto settings =
      io_settings_from_yaml("sim: { current: [0, 0.3], battery: 1 }\nradio: {}\n");
  ASSERT_TRUE(settings.has_value()) << settings.error().front();
  EXPECT_EQ(*settings,
            (IoSettings{{"sim", {{"current", List{0, 0.3}}, {"battery", std::int64_t{1}}}},
                        {"radio", {}}}));

  const auto bad = io_settings_from_yaml("sim: { current: $wind, depth: ~ }\nradio: 5\n");
  ASSERT_FALSE(bad.has_value());
  EXPECT_EQ(bad.error(), (std::vector<std::string>{"line 1: sim setting 'current' is not a value",
                                                   "line 1: sim setting 'depth' is not a value",
                                                   "line 2: 'radio' is not a map of settings"}));
  const auto twice = io_settings_from_yaml("sim: { rate: 1, rate: 2 }\nradio: {}\nradio: {}\n");
  ASSERT_FALSE(twice.has_value());
  EXPECT_EQ(twice.error(), (std::vector<std::string>{"line 1: 'sim' has 'rate' twice",
                                                     "line 3: the file has 'radio' twice"}));
  EXPECT_FALSE(io_settings_from_yaml("- sim").has_value());
  EXPECT_FALSE(io_settings_from_yaml("sim: [").has_value());
}

}  // namespace
