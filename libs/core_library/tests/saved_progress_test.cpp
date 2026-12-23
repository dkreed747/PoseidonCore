#include "poseidon/core/saved_progress.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;

TEST(SavedProgressTest, ReadsBackWhatItWrote) {
  const Progress all{
      .arguments = {{"speed", 2.0}, {"note", "$a \"b\"\n: ~"}, {"limit", Value{}}},
      .keys = {{"leg#2.count", std::int64_t{3}},
               {"at", Record{{.name = "x", .value = 0.1}, {.name = "names", .value = List{"~"}}}}},
      .nodes = {{.result = {}, .states = {}},
                {.result = Status::Success, .states = {true, List{}, 1e300}},
                {.result = Status::Failure, .states = {Value{}, "2"}}}};
  for (const Progress& progress : {all, Progress{}}) {
    EXPECT_EQ(progress_from_yaml(to_yaml(progress)), progress) << to_yaml(progress);
  }
}

TEST(SavedProgressTest, SaysWhyItCannotReadARecord) {
  EXPECT_EQ(progress_from_yaml("").error(), "no progress is on record");
  for (const std::string damaged :
       {"nodes", "{ arguments: {}, keys: {} }", "{ arguments: {}, keys: {}, nodes: [[]] }",
        "{ arguments: {}, keys: {}, nodes: [[running]] }", "{ arguments: [], keys: {}, nodes: [] }",
        "{ arguments: {"}) {
    const auto read = progress_from_yaml(damaged);
    ASSERT_FALSE(read.has_value()) << damaged;
    EXPECT_TRUE(read.error().starts_with("the progress on record ")) << read.error();
  }
}

struct Counts : Action {
  In<std::int64_t> ends{this, "ends", ""};
  State<std::int64_t> count{this};
  Status on_tick(TickContext& ctx) override {
    return ++*count < ends(ctx) ? Status::Running : Status::Success;
  }
};

struct LatestProgressTest : testing::Test {
  LatestProgressTest() {
    add_composites(registry);
    registry.add<Counts>("Counts", "");
  }
  static NodeDef counts(std::int64_t ends, std::uint32_t node) {
    return {.type = "Counts", .ports = {{"ends", Value{ends}}}, .children = {}, .id = node};
  }
  void start(const std::string& hash) {
    Tree tree = compile({.name = "route",
                         .keys = {},
                         .root = {.type = "Sequence",
                                  .ports = {},
                                  .children = {counts(13, 2), counts(99, 3)},
                                  .id = 1}},
                        registry)
                    .value();
    tree.hash = hash;
    EXPECT_TRUE(engine.start(tree));
  }
  std::shared_ptr<const Progress> tick() {
    engine.tick(now);
    auto kept = latest.after(engine, happened, now);
    now += 0.1;
    return kept;
  }

  Registry registry;
  std::vector<Event> happened;
  Engine engine{registry, [this](double, const std::vector<Event>& events) { happened = events; }};
  LatestProgress latest;
  double now = 0;
};

TEST_F(LatestProgressTest, IsLookedAtEachSecondAndWhenANodeHasEnded) {
  start(std::string(64, 'a'));
  std::vector<int> changed;
  std::shared_ptr<const Progress> before;
  for (int ticks = 1; ticks <= 26; ++ticks) {
    if (const auto kept = tick(); kept != before) {
      changed.push_back(ticks);
      before = kept;
    }
  }
  EXPECT_EQ(changed.at(0), 1);
  EXPECT_GE(changed.at(1), 11);
  EXPECT_LE(changed.size(), 3);
  EXPECT_EQ(before->nodes.at(1).result, Status::Success);
}

TEST_F(LatestProgressTest, IsNoneForAMissionThatNoRevisionNames) {
  start("");
  EXPECT_EQ(tick(), nullptr);
  engine.stop();
  start(std::string(64, 'a'));
  EXPECT_NE(tick(), nullptr);
  engine.stop();
  EXPECT_EQ(tick(), nullptr);
}

}  // namespace
