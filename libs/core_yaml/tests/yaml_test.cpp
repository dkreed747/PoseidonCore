#include "poseidon/core/yaml.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace poseidon;

struct GoTo : Node {
  Status tick(TickContext& /*ctx*/) override { return Status::Success; }
};

// Composites plus one leaf with a port of every type. Nothing here is ticked.
Registry make_registry() {
  Registry registry;
  add_composites(registry);
  registry.add(NodeManifest{
      .name = "GoTo",
      .kind = Kind::Action,
      .description = "",
      .ports = {in("target", type_of<Vec>(), "north, east, depth in metres"),
                in("speed", Type::Float, "m/s", 1.0), in("tries", Type::Int, "", std::int64_t{1}),
                in("note", Type::String, "", std::string{}), out("done", Type::Bool, "")},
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
  EXPECT_EQ(std::get<Value>(first.at("target")), (Value{Vec{10, 0, 5.5}}));
  EXPECT_EQ(std::get<Value>(first.at("speed")), Value{std::int64_t{2}});  // the compiler widens it
  EXPECT_EQ(std::get<Value>(first.at("note")), Value{std::string{"5"}});  // quoted stays a string
  EXPECT_EQ(std::get<Ref>(first.at("done")).key, "arrived");

  const auto& second = def->root.children.at(1).ports;
  EXPECT_EQ(std::get<Value>(second.at("target")), Value{Vec{}});
  EXPECT_EQ(std::get<Value>(second.at("speed")), Value{1.5});
  EXPECT_EQ(std::get<Value>(second.at("note")), Value{std::string{"$5 a leg"}});
  EXPECT_TRUE(std::holds_alternative<Unbound>(second.at("done")));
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
                                  Vec{},
                                  Vec{1, -0.5, 1e-7}};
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
          ports: { target: { north: 1 } }
        - ports: { speed: 2 }
)");
  ASSERT_FALSE(def.has_value());
  EXPECT_EQ(def.error(),
            (std::vector<std::string>{
                "line 7: node 1 (GoTo): has a bad field 'port'",
                "line 11: node 3 (GoTo): port 'target' is not a value, a list of numbers or a $key",
                "line 12: node 4 (): has no 'type'"}));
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
                "node 2 (GoTo): port 'target' holds a string, not the list<float> wanted",
                "node 3 (Warp): unknown node type"}));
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
                "line 2: key 'leg' needs a type: bool, int, float, string or vec",
                "line 3: node 0 (): is not a map", "line 4: the file has a bad field 'extra'",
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
  EXPECT_TRUE(any_has(values.error(), "more than 1000000 values"));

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
kind: subtree
interface:
  outputs: { done: bool }
  inputs:
    target: vec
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
kind: subtree
interface: { inputs: { far: vec } }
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
  EXPECT_TRUE(leg->interface == (std::vector<Port>{in("target", type_of<Vec>(), ""),
                                                   in("speed", Type::Float, "m/s", 2.0),
                                                   out("done", Type::Bool, "")}));
  const auto loaded = from_yaml(to_yaml(*leg));
  ASSERT_TRUE(loaded.has_value()) << loaded.error().front();
  EXPECT_TRUE(*loaded == *leg) << to_yaml(*leg);
  EXPECT_FALSE(from_yaml(kSurvey)->interface.has_value());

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
                             "line 5: port 'speed' default holds a string, not the float wanted",
                             "line 5: port 'far' needs a type: bool, int, float, string or vec",
                             "line 5: port 'near' has a bad field 'units'",
                             "line 5: port 'near' needs a type: bool, int, float, string or vec",
                             "line 6: port 'twice' is both an input and an output",
                             "line 6: port 'done' has a bad field 'default'",
                             "line 7: interface has a bad field 'returns'",
                             "line 1: the file has an interface, which takes 'kind: subtree'"}));
}

// A subtree used inside a subtree. Lap is use 1, and each of the three uses of Leg after it has
// its own private key.
TEST(Subtree, AMissionIsExpandedIntoTheNodesOfItsSubtrees) {
  const Registry registry = make_registry();
  const auto mission = from_yaml(R"(poseidon: 1
tree: laps
blackboard: { home: bool }
root:
  type: Sequence
  children:
    - { type: Lap, ports: { far: [10, 0, 5] } }
    - { type: Leg, ports: { target: [1, 1, 1], done: $home } }
)");
  ASSERT_TRUE(mission.has_value()) << mission.error().front();
  const auto whole = expand(*mission, library_of({kLeg, kLap}), registry);
  ASSERT_TRUE(whole.has_value()) << whole.error().front();
  const auto expected = from_yaml(R"(poseidon: 1
tree: laps
blackboard: { home: bool, Leg#2.halfway: bool, Leg#3.halfway: bool, Leg#4.halfway: bool }
root:
  type: Sequence
  children:
    - type: Sequence
      children:
        - type: Sequence
          children:
            - { type: GoTo, ports: { target: [10, 0, 5], speed: 3.0, done: $Leg#2.halfway } }
            - { type: GoTo, ports: { target: [10, 0, 5], done: ~ } }
        - type: Sequence
          children:
            - { type: GoTo, ports: { target: [0, 0, 0], speed: 2.0, done: $Leg#3.halfway } }
            - { type: GoTo, ports: { target: [0, 0, 0], done: ~ } }
    - type: Sequence
      children:
        - { type: GoTo, ports: { target: [1, 1, 1], speed: 2.0, done: $Leg#4.halfway } }
        - { type: GoTo, ports: { target: [1, 1, 1], done: $home } }
)");
  ASSERT_TRUE(expected.has_value()) << expected.error().front();
  EXPECT_TRUE(*whole == *expected) << to_yaml(*whole);
  const auto tree = compile(*whole, registry);
  ASSERT_TRUE(tree.has_value()) << tree.error().front();
  EXPECT_EQ(tree->nodes.size(), 11);
}

TEST(Subtree, AWrongUseNamesTheNode) {
  const Library library = library_of(
      {kLeg, kLap, kSurvey, "poseidon: 1\ntree: Ping\nkind: subtree\nroot: { type: Pong }\n",
       "poseidon: 1\ntree: Pong\nkind: subtree\nroot: { type: Ping }\n",
       "poseidon: 1\ntree: Peek\nkind: subtree\nroot: { type: GoTo, ports: { done: $home } }\n"});
  EXPECT_EQ(errors_of(R"(blackboard: { home: bool, name: string }
root:
  type: Sequence
  children:
    - { type: Leg, ports: { target: north, done: true, sped: 1 } }
    - { type: Leg, ports: { speed: $name } }
    - { type: Leg, ports: { target: [1, 2, 3] }, children: [{ type: GoTo }] }
    - { type: survey }
    - { type: Ping }
    - { type: Peek }
)",
                      library),
            (std::vector<std::string>{
                "node 1 (Leg): no port 'sped'",
                "node 1 (Leg): port 'target' holds a string, not the list<float> wanted",
                "node 1 (Leg): port 'done' is an output and cannot take a literal",
                "node 4 (Leg): port 'target' is required",
                "node 4 (Leg): port 'speed' is a float but key 'name' is a string",
                "node 7 (Leg): is a subtree and takes no children",
                "node 7 (survey): is a saved mission, not a subtree",
                "node 7 (Ping): uses itself, or is too many subtrees down",
                "node 7 (GoTo): port 'done' needs key 'home', which subtree Peek does not have"}));
  // What expand cannot see, compile does, at the node inside the subtree.
  EXPECT_EQ(errors_of("root: { type: Leg, ports: { target: [1, 2, 3], speed: $name } }\n", library),
            std::vector<std::string>{
                "node 1 (GoTo): port 'speed' needs key 'name', which nothing declares"});
  EXPECT_EQ(errors_of("root: { type: Leg, ports: { target: [1, 2, 3] } }\n", {}),
            std::vector<std::string>{"node 0 (Leg): unknown node type"});
  EXPECT_EQ(
      errors_of("root: { type: Sequence, children: [{ type: Fallback }] }\n",
                library_of({"poseidon: 1\ntree: Fallback\nkind: subtree\nroot: {type: GoTo}\n"})),
      std::vector<std::string>{"node 1 (Fallback): is both a node type and a saved tree"});
  EXPECT_EQ(errors_of("blackboard: { Leg#1.halfway: bool }\n"
                      "root: { type: Leg, ports: { target: [1, 2, 3], done: $Leg#1.halfway } }\n",
                      library),
            (std::vector<std::string>{
                "key 'Leg#1.halfway' has a '#', which a mission's key cannot",
                "node 0 (Leg): port 'done' needs key 'Leg#1.halfway', which the mission does not "
                "have",
                "node 0 (Leg): key 'halfway' is also a port, or a key of the mission"}));
  const auto started = expand(*from_yaml(kLeg), library, make_registry());
  ASSERT_FALSE(started.has_value());
  EXPECT_TRUE(any_has(started.error(), "only a mission can start"));
}

// Fourteen subtrees, each using the next twice, is 2^14 nodes from a handful of small files.
TEST(Subtree, AMissionThatExpandsTooFarIsRefused) {
  Library library = library_of({"poseidon: 1\ntree: S0\nkind: subtree\nroot: { type: GoTo }\n"});
  for (int level = 1; level < 15; ++level) {
    const auto tree = from_yaml(
        std::format("poseidon: 1\ntree: S{0}\nkind: subtree\n"
                    "root: {{ type: Sequence, children: [{{ type: S{1} }}, {{ type: S{1} }}] }}\n",
                    level, level - 1));
    library.emplace(tree->name, *tree);
  }
  EXPECT_EQ(
      errors_of("root: { type: S14 }\n", library),
      std::vector<std::string>{"the mission has more than 10000 nodes, or is more than 100 deep"});

  // A use that is refused makes no node, and still counts: 30 * 30 * 30 of them here.
  for (const auto& [name, used] : {std::pair{"R0", "R0"}, {"R1", "R0"}, {"R2", "R1"}}) {
    std::string text = std::format("poseidon: 1\ntree: {}\nkind: subtree\n", name);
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
            (IoSettings{{"sim", {{"current", Vec{0, 0.3}}, {"battery", std::int64_t{1}}}},
                        {"radio", {}}}));

  const auto bad = io_settings_from_yaml("sim: { current: $wind, depth: ~ }\nradio: 5\n");
  ASSERT_FALSE(bad.has_value());
  EXPECT_EQ(bad.error(), (std::vector<std::string>{"line 1: sim setting 'current' is not a value",
                                                   "line 1: sim setting 'depth' is not a value",
                                                   "line 2: 'radio' is not a map of settings"}));
  EXPECT_FALSE(io_settings_from_yaml("- sim").has_value());
  EXPECT_FALSE(io_settings_from_yaml("sim: [").has_value());
}

}  // namespace
