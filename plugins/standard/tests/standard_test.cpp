#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"

namespace {
using namespace poseidon;
using enum Status;

// What a test tells a node to do, and what the node saw.
struct Script {
  Status says = Success;
  bool flag = true;
  int ticks = 0;
  int stops = 0;
};

// Returns what its script says and writes the script's flag.
struct Scripted : Node {
  explicit Scripted(Script& script) : script{&script} {}
  Status tick(TickContext& ctx) override {
    ++script->ticks;
    flag.set(ctx, script->flag);
    return script->says;
  }
  void stop(TickContext& /*ctx*/, StopReason /*why*/) override { ++script->stops; }
  Script* script;
  Out<bool> flag{this, "flag", ""};
};

// The composites, the plugin loaded from its build directory as the Core loads it, and two
// scripted leaves: the decorated `Child`, a `Flag` to drive a key and an `Idle` alternative.
Registry catalog(Script& child, Script& flag, Script& idle) {
  Registry registry;
  add_composites(registry);
  EXPECT_EQ(load_plugins(PLUGIN_DIR, registry), std::vector<std::string>{});
  for (const auto& [name, script] :
       {std::pair{"Child", &child}, std::pair{"Flag", &flag}, std::pair{"Idle", &idle}}) {
    registry.add(NodeManifest{.name = name,
                              .kind = Kind::Action,
                              .description = "",
                              .ports = Scripted{*script}.ports(),
                              .make = [script] { return std::make_unique<Scripted>(*script); }});
  }
  return registry;
}

NodeDef node(std::string type, std::map<std::string, Binding, std::less<>> ports = {},
             std::vector<NodeDef> children = {}) {
  return {.type = std::move(type), .ports = std::move(ports), .children = std::move(children)};
}
// A decorator over the scripted child.
NodeDef over_child(std::string type, std::map<std::string, Binding, std::less<>> ports = {}) {
  return node(std::move(type), std::move(ports), {node("Child")});
}
Binding times(std::int64_t count) { return Value{count}; }
// Runs `decorated` while the flag is up and Idle while it is down, which preempts `decorated`.
NodeDef preemptable(NodeDef decorated) {
  return node(
      "Sequence", {{"memory", false}},
      {node("Flag", {{"flag", Ref{"go"}}}),
       node("Fallback", {{"memory", false}},
            {node("Guard", {{"condition", Ref{"go"}}}, {std::move(decorated)}), node("Idle")})});
}

struct StandardPlugin : testing::Test {
  void start(NodeDef root) {
    auto tree =
        compile({.name = "test", .keys = {{"go", Type::Bool}}, .root = std::move(root)}, registry);
    ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    engine.start(*std::move(tree));
  }
  // Preempts what `preemptable` wraps for one tick. From then on the tree fails without it.
  void preempt() {
    flag.flag = false;
    EXPECT_EQ(tick(Running), Running);
    flag.flag = true;
    idle.says = Failure;
  }
  // One tick, a second after the last, in which the child returns `says`.
  std::optional<Status> tick(Status says) {
    child.says = says;
    return engine.tick(now += 1);
  }

  Script child;
  Script flag;
  Script idle{.says = Running, .flag = true, .ticks = 0, .stops = 0};
  Registry registry = catalog(child, flag, idle);
  Engine engine{registry};
  double now = 0;
};

TEST_F(StandardPlugin, InverterAndForceReplaceOnlyTheFinalStatus) {
  struct Row {
    const char* type;
    Status on_success;
    Status on_failure;
  };
  for (const Row& row :
       {Row{.type = "Inverter", .on_success = Failure, .on_failure = Success},
        Row{.type = "ForceSuccess", .on_success = Success, .on_failure = Success},
        Row{.type = "ForceFailure", .on_success = Failure, .on_failure = Failure}}) {
    start(over_child(row.type));
    EXPECT_EQ(tick(Running), Running) << row.type;
    EXPECT_EQ(tick(Success), row.on_success) << row.type;
    start(over_child(row.type));
    EXPECT_EQ(tick(Failure), row.on_failure) << row.type;
  }
}

TEST_F(StandardPlugin, RetryRunsAFailingChildUpToItsLimit) {
  start(over_child("Retry", {{"times", times(3)}}));
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Failure);
  EXPECT_EQ(child.ticks, 3);

  start(over_child("Retry", {{"times", times(3)}}));
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Success), Success);
}

TEST_F(StandardPlugin, RepeatRunsASucceedingChildASetNumberOfTimes) {
  start(over_child("Repeat", {{"times", times(3)}}));
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Success), Success);

  start(over_child("Repeat", {{"times", times(3)}}));
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Failure), Failure);
}

TEST_F(StandardPlugin, RetryCountsAfreshEachTimeItStarts) {
  start(node("Repeat", {{"times", times(2)}}, {over_child("Retry", {{"times", times(2)}})}));
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Success), Running);  // Retry succeeded with one retry left unused
  EXPECT_EQ(tick(Failure), Running);  // so its second run still has two
  EXPECT_EQ(tick(Failure), Failure);
}

TEST_F(StandardPlugin, RetryAndRepeatCountAfreshAfterBeingPreempted) {
  start(preemptable(over_child("Retry", {{"times", times(2)}})));
  EXPECT_EQ(tick(Failure), Running);
  preempt();
  EXPECT_EQ(tick(Failure), Running);  // one run, not two
  EXPECT_EQ(tick(Failure), Failure);

  idle.says = Running;
  start(preemptable(over_child("Repeat", {{"times", times(2)}})));
  EXPECT_EQ(tick(Success), Running);
  preempt();
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Success), Success);
}

TEST_F(StandardPlugin, TimeoutStartsItsClockAgainAfterBeingPreempted) {
  start(preemptable(over_child("Timeout", {{"seconds", 2.5}})));
  EXPECT_EQ(tick(Running), Running);  // 1 s: the clock starts
  preempt();                          // 2 s
  EXPECT_EQ(tick(Running), Running);  // 3 s: the clock starts again
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);  // 6 s: 3 s into the second run
  EXPECT_EQ(child.stops, 2);          // once preempted, once timed out
}

TEST_F(StandardPlugin, TimeoutFailsAndStopsAChildThatRunsTooLong) {
  start(over_child("Timeout", {{"seconds", 2.5}}));
  EXPECT_EQ(tick(Running), Running);  // the clock starts here
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.stops, 0);
  EXPECT_EQ(tick(Running), Failure);  // 3 s in
  EXPECT_EQ(child.ticks, 3);
  EXPECT_EQ(child.stops, 1);
}

TEST_F(StandardPlugin, TimeoutTimesEachRunOfTheChildSeparately) {
  start(node("Repeat", {{"times", times(2)}}, {over_child("Timeout", {{"seconds", 1.5}})}));
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Running), Running);  // the second run's clock starts here
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);
}

TEST_F(StandardPlugin, GuardStopsItsChildWhenTheConditionTurnsFalse) {
  start(
      node("Sequence", {{"memory", false}},
           {node("Flag", {{"flag", Ref{"go"}}}), over_child("Guard", {{"condition", Ref{"go"}}})}));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.ticks, 2);
  flag.flag = false;
  EXPECT_EQ(tick(Running), Failure);
  EXPECT_EQ(child.ticks, 2);
  EXPECT_EQ(child.stops, 1);
}

TEST_F(StandardPlugin, OneShotRunsItsChildOnceAndKeepsTheResult) {
  start(node("Repeat", {{"times", times(3)}}, {over_child("OneShot")}));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Failure), Running);  // the child is not asked again
  EXPECT_EQ(tick(Failure), Success);
  EXPECT_EQ(child.ticks, 2);
}
}  // namespace
