#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"

namespace {
using namespace poseidon;
using enum Status;

struct Script {
  Status says = Success;
  bool flag = true;
  int ticks = 0;
  int stops = 0;
  bool throws = false;
  int run = 0;
  std::optional<StopReason> why = std::nullopt;
};

struct Scripted : Node {
  explicit Scripted(Script& script) : script{&script} {}
  Status tick(TickContext& ctx) override {
    ++script->ticks;
    script->run = ++*run;
    if (script->throws) {
      throw std::runtime_error("boom");
    }
    flag.set(ctx, script->flag);
    return fails(ctx) ? Failure : script->says;
  }
  void stop(ReadContext& /*ctx*/, StopReason why) override {
    ++script->stops;
    script->why = why;
    if (script->throws) {
      throw std::runtime_error("boom");
    }
  }
  Script* script;
  Out<bool> flag{this, "flag", ""};
  In<bool> fails{this, "fails", "", false};
  State<int> run{this};
};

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

NodeDef named(std::uint32_t name, NodeDef def) {
  def.id = name;
  return def;
}
NodeDef node(std::string type, std::map<std::string, Binding, std::less<>> ports = {},
             std::vector<NodeDef> children = {}) {
  return {.type = std::move(type), .ports = std::move(ports), .children = std::move(children)};
}
NodeDef over_child(std::string type, std::map<std::string, Binding, std::less<>> ports = {}) {
  return node(std::move(type), std::move(ports), {node("Child")});
}
Binding times(std::int64_t count) { return Value{count}; }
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
  void resume(NodeDef root) {
    now += 3600;
    const Progress left = engine.progress();
    engine.stop();
    EXPECT_TRUE(engine.resume(compiled(std::move(root)), left, 1));
  }
  void preempt() {
    flag.flag = false;
    EXPECT_EQ(tick(Running), Running);
    flag.flag = true;
    idle.says = Failure;
  }
  std::optional<Status> tick(Status says) {
    child.says = says;
    return engine.tick(now += 1);
  }

  Script child;
  Script flag;
  Script idle{.says = Running};
  Registry registry = catalog(child, flag, idle);
  std::optional<Fault> error;
  Engine engine{registry, [this](double /*now*/, const std::vector<Event>& events) {
                  for (const Event& event : events) {
                    if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
                      error = moved->error;
                    }
                  }
                }};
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
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Failure);
}

struct Lamp : Io {
  explicit Lamp(std::vector<bool>& commanded) : commanded{&commanded} {}
  void send(const Commands& commands) override {
    commanded->push_back(commands.get("example.lamp") != nullptr);
  }
  std::vector<bool>* commanded;
};

TEST_F(StandardPlugin, ARetryOfAChildThatTimedOutHasOneTickWithoutItsCommand) {
  std::vector<bool> commanded;
  registry.add(IoManifest{.name = "lamp",
                          .description = "",
                          .telemetry = {},
                          .commands = {command("example.lamp", Type::Bool, "", 10)},
                          .make = [&](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Lamp>(commanded);
                          }});
  Engine lit{registry};
  lit.start(compiled(node(
      "Retry", {{"times", times(3)}},
      {node("Timeout", {{"seconds", 1.0}}, {node("Child", {{"flag", Ref{"example.lamp"}}})})})));
  child.says = Running;
  for (int second = 1; second <= 6; ++second) {
    EXPECT_EQ(lit.tick(second), Running);
  }
  EXPECT_EQ(commanded, (std::vector{true, true, false, true, true, false}));
}

TEST_F(StandardPlugin, RetryAndRepeatCountAfreshAfterBeingPreempted) {
  start(preemptable(over_child("Retry", {{"times", times(2)}})));
  EXPECT_EQ(tick(Failure), Running);
  preempt();
  EXPECT_EQ(tick(Failure), Running);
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
  EXPECT_EQ(tick(Running), Running);
  preempt();
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);
  EXPECT_EQ(child.stops, 2);
}

TEST_F(StandardPlugin, TimeoutFailsAndStopsAChildThatRunsTooLong) {
  start(over_child("Timeout", {{"seconds", 2.5}}));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.stops, 0);
  EXPECT_EQ(tick(Running), Failure);
  EXPECT_EQ(child.ticks, 3);
  EXPECT_EQ(child.stops, 1);
}

TEST_F(StandardPlugin, TimeoutTimesEachRunOfTheChildSeparately) {
  start(node("Repeat", {{"times", times(2)}}, {over_child("Timeout", {{"seconds", 1.5}})}));
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Running), Running);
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

struct Gauge : Io {};

struct NumberGuards : testing::Test {
  NumberGuards() {
    registry.add(IoManifest{.name = "gauge",
                            .description = "",
                            .telemetry = {telemetry("example.level", Type::Float, "", 1.5),
                                          telemetry("example.count", Type::Int, "")},
                            .commands = {},
                            .make = [this](Ingest& made, const Settings& /*settings*/) {
                              ingest = &made;
                              return std::make_unique<Gauge>();
                            }});
    engine = std::make_unique<Engine>(registry,
                                      [this](double /*now*/, const std::vector<Event>& events) {
                                        for (const Event& event : events) {
                                          if (const auto* fault = std::get_if<Fault>(&event)) {
                                            faults.push_back(fault->what);
                                          }
                                        }
                                      });
  }
  [[nodiscard]] auto compiled(NodeDef root) const {
    return compile({.name = "test", .keys = {}, .root = std::move(root)}, registry);
  }
  void start(NodeDef root) {
    child = {.says = Running};
    faults.clear();
    auto tree = compiled(std::move(root));
    ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    ASSERT_TRUE(engine->start(*std::move(tree), true));
  }
  std::optional<Status> tick() { return engine->tick(now += 1); }
  std::optional<Status> tick(double level) {
    ingest->push("example.level", level);
    return tick();
  }

  Script child;
  Script flag;
  Script idle;
  Registry registry = catalog(child, flag, idle);
  Ingest* ingest = nullptr;
  std::vector<std::string> faults;
  std::unique_ptr<Engine> engine;
  double now = 0;
};

NodeDef while_level(const std::string& guard, Binding limit) {
  return over_child(guard, {{"value", Ref{"example.level"}}, {"limit", std::move(limit)}});
}

TEST_F(NumberGuards, EachStopsItsChildInTheTickInWhichTheNumberReachesTheLimit) {
  struct Row {
    const char* guard;
    double holds;
    double breached;
  };
  for (const Row& row : {Row{.guard = "GuardAbove", .holds = 0.31, .breached = 0.3},
                         Row{.guard = "GuardAbove", .holds = 0.31, .breached = 0.29},
                         Row{.guard = "GuardAbove", .holds = 0.31, .breached = std::nan("")},
                         Row{.guard = "GuardBelow", .holds = 0.29, .breached = 0.3},
                         Row{.guard = "GuardBelow", .holds = 0.29, .breached = 0.31},
                         Row{.guard = "GuardBelow", .holds = 0.29, .breached = std::nan("")}}) {
    start(while_level(row.guard, 0.3));
    EXPECT_EQ(tick(row.holds), Running) << row.guard;
    EXPECT_EQ(tick(row.holds), Running) << row.guard;
    EXPECT_EQ(child.stops, 0) << row.guard;
    EXPECT_EQ(tick(row.breached), Failure) << row.guard << row.breached;
    EXPECT_EQ(child.ticks, 2) << row.guard;
    EXPECT_EQ(child.stops, 1) << row.guard;
    EXPECT_EQ(faults, std::vector<std::string>{}) << row.guard;
  }
}

TEST_F(NumberGuards, EachEndsAsItsChildDoes) {
  for (const auto& [guard, level] : {std::pair{"GuardAbove", 1.0}, std::pair{"GuardBelow", 0.0}}) {
    for (const Status end : {Success, Failure}) {
      start(while_level(guard, 0.3));
      child.says = end;
      EXPECT_EQ(tick(level), end) << guard;
    }
  }
}

TEST_F(NumberGuards, OneInTheOtherHoldsTheNumberBetweenTwoLimits) {
  const NodeDef between = node("GuardAbove", {{"value", Ref{"example.level"}}, {"limit", 2}},
                               {while_level("GuardBelow", 5)});
  for (const double outside : {2.0, 5.0}) {
    start(between);
    EXPECT_EQ(tick(3), Running);
    EXPECT_EQ(tick(outside), Failure);
    EXPECT_EQ(child.stops, 1);
  }
}

TEST_F(NumberGuards, ANumberThatIsMissingOrTooOldFailsWithAFaultThatNamesItsKey) {
  start(while_level("GuardAbove", 0.3));
  EXPECT_EQ(tick(), Failure);
  ASSERT_EQ(faults.size(), 1);
  EXPECT_NE(faults.front().find("'example.level'"), std::string::npos) << faults.front();
  EXPECT_EQ(child.ticks, 0);

  start(while_level("GuardBelow", 0.3));
  EXPECT_EQ(tick(0.1), Running);
  EXPECT_EQ(tick(), Running);
  EXPECT_EQ(tick(), Failure);
  ASSERT_EQ(faults.size(), 1);
  EXPECT_NE(faults.front().find("'example.level'"), std::string::npos) << faults.front();
  EXPECT_EQ(child.stops, 1);
}

TEST_F(NumberGuards, OneThatCouldNeverAskItsQuestionIsRefusedBeforeItRuns) {
  const Binding level = Ref{"example.level"};
  const std::map<std::string, std::map<std::string, Binding, std::less<>>> refused{
      {"port 'value' is required", {{"limit", 0.3}}},
      {"port 'limit' is required", {{"value", level}}},
      {"port 'limit' must be a finite number", {{"value", level}, {"limit", std::nan("")}}},
      {"port 'value' is a float but key 'example.count' is a int",
       {{"value", Ref{"example.count"}}, {"limit", 3}}}};
  for (const std::string guard : {"GuardAbove", "GuardBelow"}) {
    for (const auto& [why, ports] : refused) {
      const auto tree = compiled(over_child(guard, ports));
      ASSERT_FALSE(tree.has_value()) << guard << why;
      EXPECT_EQ(tree.error(), std::vector<std::string>{std::format("node 1 ({}): {}", guard, why)});
    }
  }
}

TEST_F(StandardPlugin, OneShotRunsItsChildOnceAndKeepsTheResult) {
  start(node("Repeat", {{"times", times(3)}}, {over_child("OneShot")}));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Failure), Running);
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
  resume(retry);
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
  EXPECT_EQ(tick(Running), Running);
  resume(timeout);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);
  resume(timeout);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Failure);
}

struct Silence : StandardPlugin {
  const Registry& with_team() {
    add_team(registry);
    return registry;
  }
  Engine quiet{with_team()};
};

TEST_F(Silence, LastsAsLongAsItMayAndTheMissionGoesOn) {
  quiet.start(compiled(node("StaySilent", {{"at_most", 2.5}})));
  EXPECT_EQ(quiet.silent_until(), std::nullopt);
  for (const double second : {1, 2, 3}) {
    EXPECT_EQ(quiet.tick(second), Running);
    EXPECT_EQ(quiet.silent_until(), 3.5);
  }
  EXPECT_EQ(quiet.tick(4), Running);
  EXPECT_EQ(quiet.tick(6), Running);
  EXPECT_EQ(quiet.silent_until(), std::nullopt);
}

TEST_F(Silence, EndsWithTheMissionThatAskedForIt) {
  quiet.set_fallback(compiled(node("Idle")));
  quiet.start(
      compiled(node("Parallel", {}, {node("StaySilent", {{"at_most", 60.0}}), node("Child")})));
  child.says = Running;
  quiet.tick(1);
  EXPECT_EQ(quiet.silent_until(), 61);
  child.says = Failure;
  quiet.tick(2);
  EXPECT_EQ(quiet.mission().phase, Phase::Recovery);
  EXPECT_EQ(quiet.silent_until(), std::nullopt);
  quiet.stop();
  quiet.start(compiled(node("StaySilent", {{"at_most", 60.0}})));
  quiet.tick(3);
  EXPECT_EQ(quiet.silent_until(), 63);
  quiet.stop();
  EXPECT_EQ(quiet.silent_until(), std::nullopt);
}

TEST_F(Silence, BeginsAnewAfterATimeoutAndGoesOnAfterARestart) {
  const NodeDef root =
      node("Retry", {{"times", times(9)}},
           {node("Timeout", {{"seconds", 2.5}}, {node("StaySilent", {{"at_most", 60.0}})})});
  quiet.start(compiled(root));
  std::vector<std::optional<double>> until;
  for (int second = 1; second <= 6; ++second) {
    quiet.tick(second);
    until.push_back(quiet.silent_until());
  }
  EXPECT_EQ(until, (std::vector<std::optional<double>>{61, 61, 61, std::nullopt, 65, 65}));
  const Progress left = quiet.progress();
  quiet.stop();
  EXPECT_TRUE(quiet.resume(compiled(root), left, 1));
  quiet.tick(100);
  EXPECT_EQ(quiet.silent_until(), 159);
}

TEST_F(Silence, OfNoLengthOrOverADayIsRefused) {
  for (const double seconds : {0.0, -1.0, 86'401.0, std::nan("")}) {
    EXPECT_FALSE(compile(
        {.name = "test", .keys = {}, .root = node("StaySilent", {{"at_most", seconds}})}, registry))
        << seconds;
  }
}

TEST_F(StandardPlugin, OneShotDoesNotRunItsChildAgainWhenTheMissionResumes) {
  const NodeDef once = node("Repeat", {{"times", times(3)}}, {over_child("OneShot")});
  start(once);
  EXPECT_EQ(tick(Success), Running);
  resume(once);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Success);
  EXPECT_EQ(child.ticks, 1);
}

TEST_F(StandardPlugin, AOneShotWhoseChildFailedHasNoSecondTryWhenTheMissionResumes) {
  start(over_child("OneShot"));
  EXPECT_EQ(tick(Failure), Failure);
  resume(over_child("OneShot"));
  EXPECT_EQ(tick(Success), Failure);
  EXPECT_EQ(child.ticks, 1);
}

TEST_F(StandardPlugin, AFallbackThatRepeatsOnResumeRunsItsFailedChildrenAgain) {
  const NodeDef root =
      node("Fallback", {{"repeat_on_resume", true}}, {node("Child"), node("Idle")});
  start(root);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(child.ticks, 1);
  resume(root);
  EXPECT_EQ(tick(Failure), Running);
  EXPECT_EQ(child.ticks, 2);
}

TEST_F(StandardPlugin, AMissionPastItsTimeLimitResumesWithWhatHadFinishedAndTheTimeItRan) {
  const NodeDef root =
      node("Sequence", {}, {node("Child"), node("Timeout", {{"seconds", 1.5}}, {node("Idle")})});
  engine.set_time_limit(1.5);
  start(root);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Success), Failure);
  EXPECT_EQ(idle.stops, 1);
  resume(root);
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(child.ticks, 1);
  EXPECT_EQ(tick(Success), Failure);
}

TEST_F(StandardPlugin, AMissionThatReplacesItselfStartsWithItsStateAsDeclared) {
  for (int flight = 0; flight < 2; ++flight) {
    EXPECT_TRUE(engine.start(compiled(node("Child")), true));
    EXPECT_EQ(tick(Running), Running);
    EXPECT_EQ(child.run, 1);
  }
}

TEST_F(StandardPlugin, AStopThatThrewIsNotRepeatedWhileTheTreeFlies) {
  const NodeDef last = named(2, node("Child"));
  start(named(1, node("Sequence", {}, {last})));
  EXPECT_EQ(tick(Running), Running);
  child.throws = true;
  EXPECT_TRUE(
      engine.edit(compiled(named(1, node("Sequence", {}, {named(3, node("Idle")), last})))));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.stops, 1);
}

TEST_F(StandardPlugin, ANodeHearsWhyItIsStopped) {
  child.throws = true;
  start(node("Child"));
  EXPECT_EQ(tick(Running), Failure);
  EXPECT_EQ(child.why, StopReason::Completed);
  child.throws = false;
  {
    Engine brief{registry};
    brief.start(compiled(node("Child")));
    child.says = Running;
    EXPECT_EQ(brief.tick(1), Running);
  }
  EXPECT_EQ(child.why, StopReason::MissionStopped);
  EXPECT_EQ(child.stops, 2);

  start(named(1, node("Parallel", {},
                      {named(2, node("Child")), named(3, node("Sequence", {}, {node("Idle")}))})));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_TRUE(engine.edit(compiled(named(1, node("Parallel", {}, {named(2, node("Child"))})))));
  EXPECT_EQ(idle.why, StopReason::Edited);
  EXPECT_EQ(child.stops, 2);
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
  EXPECT_EQ(tick(Running), Failure);
  EXPECT_EQ(child.stops, 1);
}

TEST_F(StandardPlugin, ADecoratorOrCompositeReadsAPortThatALiveEditChangedInItsNextTick) {
  const auto edited = [this](const NodeDef& before, Status says, const NodeDef& after) {
    start(named(1, before));
    EXPECT_EQ(tick(says), Running);
    const int stops = child.stops + idle.stops;
    EXPECT_TRUE(engine.edit(compiled(named(1, after))));
    EXPECT_EQ(child.stops + idle.stops, stops);
    return tick(says);
  };
  const std::vector<NodeDef> children{named(2, node("Child")), named(3, node("Idle"))};
  EXPECT_EQ(edited(node("Retry", {{"times", times(9)}}, {children.front()}), Failure,
                   node("Retry", {{"times", times(2)}}, {children.front()})),
            Failure);
  EXPECT_EQ(edited(node("Parallel", {{"successes", times(2)}}, children), Success,
                   node("Parallel", {{"successes", times(1)}}, children)),
            Success);
  const auto fails_with = [&children](std::int64_t failures) {
    return node("Parallel", {{"successes", times(1)}, {"failures", times(failures)}}, children);
  };
  EXPECT_EQ(edited(fails_with(2), Failure, fails_with(1)), Failure);
  child.ticks = 0;
  EXPECT_EQ(edited(node("Sequence", {{"memory", true}}, children), Success,
                   node("Sequence", {{"memory", false}}, children)),
            Running);
  EXPECT_EQ(child.ticks, 2);
}

TEST_F(StandardPlugin, ALiveEditThatMovesAndChangesAFinishedActionIsForItsNextRun) {
  const auto rounds = [](bool edited) {
    NodeDef steps =
        named(2, node("Sequence", {},
                      {named(3, node("Child", {{"fails", edited}})), named(4, node("Idle"))}));
    if (edited) {
      steps.children.insert(steps.children.begin(), named(5, node("Flag")));
    }
    return named(1, node("Repeat", {{"times", times(2)}}, {std::move(steps)}));
  };
  start(rounds(false));
  EXPECT_EQ(tick(Success), Running);
  EXPECT_TRUE(engine.edit(compiled(rounds(true))));
  idle.says = Success;
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(child.ticks, 1);
  EXPECT_EQ(tick(Success), Failure);
}

TEST_F(StandardPlugin, AnEditedActionKeepsItsStateWhileItsParentRunsAnotherChildFirst) {
  start(named(1, node("Sequence", {}, {named(2, node("Child"))})));
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_TRUE(engine.edit(compiled(
      named(1, node("Sequence", {},
                    {named(3, node("Idle")), named(2, node("Child", {{"flag", Ref{"go"}}}))})))));
  EXPECT_EQ(child.why, StopReason::Edited);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.ticks, 2);
  idle.says = Success;
  EXPECT_EQ(tick(Running), Running);
  EXPECT_EQ(child.run, 3);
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
  EXPECT_EQ(tick(Success), Running);
  EXPECT_EQ(tick(Running), Running);
  EXPECT_TRUE(engine.edit(compiled(rounds(false))));
  EXPECT_EQ(tick(Success), Success);
  EXPECT_EQ(flag.ticks, 2);
  EXPECT_EQ(child.stops, 0);
}

TEST_F(StandardPlugin, AFailedMissionNamesTheDecoratorThatEndedItOrTheChildThatDid) {
  struct Row {
    const char* type;
    std::map<std::string, Binding, std::less<>> ports;
    Status child;
    bool go;
    std::size_t failed;
  };
  for (const Row& row :
       {Row{.type = "Timeout",
            .ports = {{"seconds", 1.5}},
            .child = Running,
            .go = true,
            .failed = 2},
        Row{.type = "Timeout",
            .ports = {{"seconds", 1.5}},
            .child = Failure,
            .go = true,
            .failed = 3},
        Row{.type = "Guard",
            .ports = {{"condition", Ref{"go"}}},
            .child = Running,
            .go = false,
            .failed = 2},
        Row{.type = "Inverter", .ports = {}, .child = Success, .go = true, .failed = 2},
        Row{.type = "Retry",
            .ports = {{"times", times(2)}},
            .child = Failure,
            .go = true,
            .failed = 3}}) {
    flag.flag = row.go;
    start(node("Sequence", {},
               {node("Flag", {{"flag", Ref{"go"}}}), over_child(row.type, row.ports)}));
    std::optional<Status> ended;
    for (int ticks = 0; ticks < 5 && ended != Failure; ++ticks) {
      ended = tick(row.child);
    }
    EXPECT_EQ(ended, Failure) << row.type;
    EXPECT_EQ(error.value_or(Fault{}).node, row.failed) << row.type;
  }
}
}  // namespace
