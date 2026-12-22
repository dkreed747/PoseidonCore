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
  [[nodiscard]] Tree compiled(NodeDef root) const {
    auto tree =
        compile({.name = "test", .keys = {{"go", Type::Bool}}, .root = std::move(root)}, registry);
    EXPECT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    return tree.value_or(Tree{});
  }
  void start(NodeDef root) { engine.start(compiled(std::move(root))); }
  // Starts the mission that runs, or that failed last, again with new nodes that pick up where the
  // old ones were, an hour later.
  void resume(NodeDef root) {
    now += 3600;
    engine.start(compiled(std::move(root)), true, engine.progress());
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

TEST_F(StandardPlugin, RetryAndRepeatGoOnCountingWhenTheMissionResumes) {
  const NodeDef retry = over_child("Retry", {{"times", times(3)}});
  start(retry);
  EXPECT_EQ(tick(Failure), Running);
  resume(retry);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Failure);
  resume(retry);  // out of retries, it failed the mission: it has them all again
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Failure);

  const NodeDef repeat = over_child("Repeat", {{"times", times(2)}});
  start(repeat);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Failure), Failure);
  resume(repeat);
  EXPECT_EQ(tick(Success), Success);
}

TEST_F(StandardPlugin, TimeoutHasTheTimeItHadLeftWhenTheMissionResumes) {
  const NodeDef timeout = over_child("Timeout", {{"seconds", 2.5}});
  start(timeout);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);  // 1 s in
  resume(timeout);
  EXPECT_EQ(tick(Running), Running);  // the hour between does not count
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);  // 3 s in
  resume(timeout);                    // its time was up, so it has all of it again
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);
}

TEST_F(StandardPlugin, OneShotDoesNotRunItsChildAgainWhenTheMissionResumes) {
  // Repeat has forgotten the child's run by then. OneShot has not.
  const NodeDef once = node("Repeat", {{"times", times(3)}}, {over_child("OneShot")});
  start(once);
  EXPECT_EQ(tick(Success), Running);
  resume(once);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Success);
  EXPECT_EQ(child.ticks, 1);
}

TEST_F(StandardPlugin, ALiveEditOfADecoratorsSettingLeavesItsChildRunning) {
  const auto timeout = [](double seconds) {
    NodeDef root = over_child("Timeout", {{"seconds", seconds}});
    root.id = 1;
    root.children.front().id = 2;
    return root;
  };
  start(timeout(9));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_TRUE(engine.edit(compiled(timeout(1.5))));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.stops, 0);
  EXPECT_EQ(tick(Running), Failure);  // 2 s in: the time before the edit counts
  EXPECT_EQ(child.stops, 1);
}

TEST_F(StandardPlugin, ALiveEditInALaterRunOfARepeatedSequenceKeepsItsPlace) {
  const auto rounds = [](bool with_last) {
    NodeDef steps = node("Sequence", {}, {node("Flag"), node("Child"), node("Idle")});
    steps.id = 2;
    for (std::uint32_t name = 3; NodeDef& step : steps.children) {
      step.id = name++;
    }
    if (!with_last) {
      steps.children.pop_back();
    }
    NodeDef root = node("Repeat", {{"times", times(2)}}, {std::move(steps)});
    root.id = 1;
    return root;
  };
  idle.says = Success;
  start(rounds(true));
  EXPECT_EQ(tick(Success), Running);  // the first round ran every step
  EXPECT_EQ(tick(Running), Running);  // the second is at its second step
  EXPECT_TRUE(engine.edit(compiled(rounds(false))));
  EXPECT_EQ(tick(Success), Success);
  EXPECT_EQ(flag.ticks, 2);  // once a round
  EXPECT_EQ(child.stops, 0);
}
}  // namespace
