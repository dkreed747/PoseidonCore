#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"

namespace {
using namespace poseidon;

// The plugin loaded from its build directory, as the Core loads it. The test knows `example.Band`
// only as the Core does: by the description the plugin registered.
struct ExamplePlugin : testing::Test {
  ExamplePlugin() { EXPECT_EQ(load_plugins(PLUGIN_DIR, registry), std::vector<std::string>{}); }

  // One tick of a tree that is a single Within, its margin bound to a key.
  std::optional<Status> within(std::map<std::string, Binding, std::less<>> ports) {
    ports.insert({"margin", Ref{"margin"}});
    auto tree = compile({.name = "test",
                         .keys = {{"margin", Type::Float}},
                         .root = {.type = "Within", .ports = std::move(ports), .children = {}}},
                        registry);
    EXPECT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    Engine engine{registry, [this](double /*now*/, const std::vector<Event>& events) {
                    for (const Event& event : events) {
                      if (const auto* written = std::get_if<KeyWritten>(&event)) {
                        margin = std::get<double>(written->value);
                      }
                    }
                  }};
    engine.start(std::move(tree).value());
    return engine.tick(1);
  }

  Registry registry;
  double margin = 0;
};

TEST_F(ExamplePlugin, AStructPortTakesItsDefault) {
  EXPECT_EQ(within({{"value", 0.25}}), Status::Success);
  EXPECT_DOUBLE_EQ(margin, 0.25);
  EXPECT_EQ(within({{"value", 1.5}}), Status::Failure);
  EXPECT_DOUBLE_EQ(margin, -0.5);
}

TEST_F(ExamplePlugin, AStructPortTakesALiteralWithFieldsInAnyOrderAndIntsForFloats) {
  const Value band = Record{{.name = "high", .value = 20}, {.name = "low", .value = 10}};
  EXPECT_EQ(within({{"value", 12.0}, {"band", band}}), Status::Success);
  EXPECT_DOUBLE_EQ(margin, 2);
}

TEST_F(ExamplePlugin, AFieldALiteralLeavesOutTakesItsCppDefault) {
  // Band's `high` is 0 in C++, so this band is from -5 to 0.
  const Value band = Record{{.name = "low", .value = -5}};
  EXPECT_EQ(within({{"value", -1.0}, {"band", band}}), Status::Success);
  EXPECT_DOUBLE_EQ(margin, 1);
}

TEST_F(ExamplePlugin, ALiteralThatIsNotTheStructIsRefusedBeforeItRunsAndNamesTheField) {
  const auto refused = [this](const Value& band) {
    const auto tree = compile(
        {.name = "test",
         .keys = {},
         .root = {.type = "Within", .ports = {{"value", 1.0}, {"band", band}}, .children = {}}},
        registry);
    return tree.has_value() ? std::vector<std::string>{} : tree.error();
  };
  EXPECT_EQ(refused(Record{{.name = "low", .value = "deep"}}),
            std::vector<std::string>{
                "node 0 (Within): port 'band' field 'low' holds a string, not the float wanted"});
  EXPECT_EQ(refused(Record{{.name = "hihg", .value = 1}}),
            std::vector<std::string>{"node 0 (Within): port 'band' holds a field 'hihg', not one "
                                     "of example.Band: low, high"});
}

TEST_F(ExamplePlugin, TheCatalogDescribesTheStruct) {
  ASSERT_TRUE(registry.types().contains("example.Band"));
  EXPECT_EQ(registry.types().find("example.Band")->second.names,
            (std::vector<std::string>{"low", "high"}));
}
}  // namespace
