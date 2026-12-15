#include "poseidon/core/yaml.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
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
      .ports = {in("target", Type::Vec, "north, east, depth in metres"),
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
  EXPECT_EQ(to_yaml(*loaded), saved);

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
  EXPECT_EQ(tree.error(), (std::vector<std::string>{"node 2 (GoTo): port 'target' takes a vec",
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
