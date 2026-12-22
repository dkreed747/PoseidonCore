// What a port read tells of a value's age, through the real engine. The docs site shows the marked
// parts.
#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"

namespace {
using poseidon::In;
using poseidon::Ref;
using poseidon::Status;

// docs: sample
// Counts the fixes it was given. Fails once the last one is too old to use.
class CountFixes : public poseidon::Action {
 public:
  Status on_start(poseidon::TickContext& ctx) override {
    last_ = 0;  // so that each run counts the fix it finds
    return on_tick(ctx);
  }
  Status on_tick(poseidon::TickContext& ctx) override {
    const auto fix = fix_.sample(ctx);
    if (fix.value == nullptr) {
      if (fix.tick == 0) {
        return Status::Running;  // none yet
      }
      ctx.fault(std::format("no fix for {:.1f} s", fix.age));
      return Status::Failure;
    }
    if (fix.tick != last_) {  // new since the last read
      last_ = fix.tick;
      count_.set(ctx, ++*counted_);
    }
    return Status::Running;
  }

 private:
  In<std::optional<double>> fix_{this, "fix", "metres", Ref{"example.fix"}};
  poseidon::Out<int> count_{this, "count", "How many so far"};
  poseidon::State<int> counted_{this};
  std::uint64_t last_ = 0;
};
// docs: end sample

// docs: batch
// A sonar that pings faster than the Core ticks. Its key is a list: the pings since the last tick.
class Sonar : public poseidon::Io {
 public:
  // An empty list to begin with, so that a mission's first tick finds one.
  explicit Sonar(poseidon::Ingest& ingest) : ingest_{&ingest} { push({}); }

  // The key, for the `telemetry` of its IoManifest.
  static poseidon::Key pings_key() {
    return poseidon::telemetry("example.pings", poseidon::type_of<std::vector<double>>(),
                               "metres, each ping since the last tick");
  }

  // Called by the sonar's own thread for each ping.
  void heard(double range) {
    const std::scoped_lock lock{mutex_};
    pings_.push_back(range);
  }
  // Called by the Core after every tick. An empty list is pushed too, or the next tick would read
  // the last pings again.
  void send(const poseidon::Commands& /*commands*/) override {
    std::vector<double> batch;
    {
      const std::scoped_lock lock{mutex_};
      batch.swap(pings_);
    }
    push(batch);
  }

 private:
  void push(const std::vector<double>& batch) { ingest_->push(pings_key().name, batch); }
  poseidon::Ingest* ingest_;
  std::mutex mutex_;
  std::vector<double> pings_;  // guarded by mutex_
};
// docs: end batch

using namespace poseidon;

// Reports each part of its sample as text, so a test sees what the node saw.
struct Look : Action {
  In<std::optional<double>> at{this, "at", ""};
  Status on_tick(TickContext& ctx) override {
    const auto now = at.sample(ctx);
    ctx.fault(std::format("{} age {:.1f} tick {}{}",
                          now.value != nullptr ? std::to_string(static_cast<int>(*now.value)) : "-",
                          now.age, now.tick, now.bound ? "" : " unbound"));
    return Status::Running;
  }
};
// Commands once.
struct Command : Condition {
  Out<double> speed{this, "speed", "", Ref{"example.speed"}};
  bool evaluate(TickContext& ctx) override {
    speed.set(ctx, 3);
    return true;
  }
};
// Commands, and then runs its child.
struct Lead : Decorator {
  Out<double> speed{this, "speed", "", Ref{"example.speed"}};
  Status tick(TickContext& ctx) override {
    speed.set(ctx, 1);
    return ctx.tick_child(0);
  }
};
struct Needs : Action {
  In<double> at{this, "at", ""};
  Status on_tick(TickContext& ctx) override {
    static_cast<void>(at(ctx));
    return Status::Running;
  }
};
struct Sum : Action {
  In<std::vector<double>> pings{this, "pings", "", Ref{"example.pings"}};
  Out<double> total{this, "total", "", Ref{"total"}};
  double sum = 0;
  Status on_tick(TickContext& ctx) override {
    for (const double ping : pings(ctx)) {
      sum += ping;
    }
    total.set(ctx, sum);
    return Status::Running;
  }
};

// Runs its child again whenever it has ended.
struct Again : Decorator {
  Status tick(TickContext& ctx) override {
    ctx.tick_child(0);
    return Status::Running;
  }
};

// Keeps the speed of the last send.
struct Helm : Io {
  explicit Helm(std::optional<double>& speed) : sent{&speed} {}
  void send(const Commands& commands) override {
    const Value* speed = commands.get("example.speed");
    *sent = speed == nullptr ? std::nullopt : std::optional{std::get<double>(*speed)};
  }
  std::optional<double>* sent;
};

struct Freshness : testing::Test {
  Freshness() {
    add_composites(registry);
    registry.add(IoManifest{
        .name = "sonar",
        .description = "",
        .telemetry = {telemetry("example.fix", Type::Float, "", 1.5), Sonar::pings_key()},
        .commands = {},
        .make =
            [this](Ingest& ingest, const Settings& /*settings*/) {
              auto made = std::make_unique<Sonar>(ingest);
              sonar = made.get();
              return made;
            },
    });
    registry.add(IoManifest{.name = "helm",
                            .description = "",
                            .telemetry = {},
                            .commands = {command("example.speed", Type::Float, "", 1.5)},
                            .make = [this](Ingest& /*ingest*/, const Settings& /*settings*/) {
                              return std::make_unique<Helm>(sent);
                            }});
    registry.add<CountFixes>("CountFixes", "");
    registry.add<Again>("Again", "");
    registry.add<Command>("Command", "");
    registry.add<Lead>("Lead", "");
    registry.add<Look>("Look", "");
    registry.add<Needs>("Needs", "");
    registry.add<Sum>("Sum", "");
    engine = std::make_unique<Engine>(
        registry, [this](double /*now*/, const std::vector<Event>& events) {
          for (const Event& event : events) {
            if (const auto* fault = std::get_if<Fault>(&event)) {
              said = fault->what;
            } else if (const auto* written = std::get_if<KeyWritten>(&event)) {
              keys.insert_or_assign(written->key, *written->value);
            }
          }
        });
  }
  // A tree whose root has the id 1, so that a live edit knows it again.
  [[nodiscard]] Tree compiled(std::string type, std::map<std::string, Binding, std::less<>> ports,
                              std::vector<NodeDef> children = {}) const {
    auto tree = compile({.name = "test",
                         .keys = {{"total", Type::Float}, {"count", Type::Int}},
                         .root = {.type = std::move(type),
                                  .ports = std::move(ports),
                                  .children = std::move(children),
                                  .id = 1}},
                        registry);
    EXPECT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    return std::move(tree).value_or(Tree{});
  }
  void start(std::string type, std::map<std::string, Binding, std::less<>> ports,
             std::vector<NodeDef> children = {}) const {
    ASSERT_TRUE(
        engine->start(compiled(std::move(type), std::move(ports), std::move(children)), true));
  }
  // One tick a second. What the node, or the engine for it, said in it.
  std::string tick() {
    said.clear();
    result = engine->tick(++now);
    return said;
  }

  Registry registry;
  Sonar* sonar = nullptr;
  std::optional<double> sent;  // the speed, in the last tick
  std::unique_ptr<Engine> engine;
  std::string said;
  std::map<std::string, Value, std::less<>> keys;
  std::optional<Status> result;
  double now = 0;
};

TEST_F(Freshness, ASampleSaysHowOldAValueIsAndTellsStaleFromUnset) {
  start("Look", {{"at", Ref{"example.fix"}}});
  EXPECT_EQ(tick(), "- age inf tick 0");  // the first tick is number 2
  engine->push("example.fix", 7.0);
  EXPECT_EQ(tick(), "7 age 0.0 tick 3");
  EXPECT_EQ(tick(), "7 age 1.0 tick 3");
  EXPECT_EQ(tick(), "- age 2.0 tick 3");  // too old
  engine->push("example.fix", 7.0);       // the same number is a new value
  EXPECT_EQ(tick(), "7 age 0.0 tick 6");
}

TEST_F(Freshness, TheLastOfTwoSamplesInOneTickIsTheOneRead) {
  start("Look", {{"at", Ref{"example.fix"}}});
  engine->push("example.fix", 7.0);
  engine->push("example.fix", 8.0);
  EXPECT_EQ(tick(), "8 age 0.0 tick 2");
}

TEST_F(Freshness, ALiteralIsAlwaysFreshAndAnUnsetCommandWasNeverWritten) {
  start("Look", {{"at", 7.0}});
  EXPECT_EQ(tick(), "7 age 0.0 tick 1");
  EXPECT_EQ(tick(), "7 age 0.0 tick 1");
  start("Look", {});
  EXPECT_EQ(tick(), "- age inf tick 0 unbound");
  start("Look", {{"at", Ref{"example.speed"}}});
  EXPECT_EQ(tick(), "- age inf tick 0");
}

TEST_F(Freshness, ACommandReadsLikeAnyKeyUntilAStopReleasesIt) {
  start("Sequence", {},
        {{.type = "Command", .ports = {}, .children = {}},
         {.type = "Look", .ports = {{"at", Ref{"example.speed"}}}, .children = {}}});
  EXPECT_EQ(tick(), "3 age 0.0 tick 2");
  EXPECT_EQ(tick(), "3 age 1.0 tick 2");
  EXPECT_EQ(tick(), "- age 2.0 tick 2");
  start("Look", {{"at", Ref{"example.speed"}}});  // the mission before it was stopped
  EXPECT_EQ(tick(), "- age inf tick 0");
}

TEST_F(Freshness, WhatATreeCommandsInTheTickItFailsInIsSentOnce) {
  start("Sequence", {},
        {{.type = "Command", .ports = {}, .children = {}},
         {.type = "Needs", .ports = {{"at", Ref{"example.fix"}}}, .children = {}}});
  tick();
  EXPECT_EQ(result, Status::Failure);
  EXPECT_EQ(sent, 3);
  tick();
  EXPECT_EQ(sent, std::nullopt);
}

TEST_F(Freshness, ANodeCannotCommandWhatTheOneAboveItCommands) {
  start("Lead", {}, {{.type = "Command", .ports = {}, .children = {}}});
  EXPECT_EQ(tick(),
            "node 2 (Command) cannot command key 'example.speed': node 1 (Lead) commanded it in "
            "this tick");
  EXPECT_EQ(result, Status::Failure);
  EXPECT_EQ(sent, 1);
}

TEST_F(Freshness, AKeyWrittenBeforeTheFirstTickIsNotTakenForUnset) {
  auto tree = compile(
      {.name = "test",
       .keys = {{"total", Type::Float}},
       .root = {.type = "Sequence",
                .ports = {},
                .children = {{.type = "Look", .ports = {{"at", Ref{"total"}}}, .children = {}},
                             {.type = "Sum", .ports = {}, .children = {}}}}},
      registry);
  ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
  const Progress saved{.keys = {{"total", 4.0}}, .nodes = std::vector<Progress::Node>(3)};
  ASSERT_TRUE(engine->start(*std::move(tree), false, saved));  // as after a restart
  EXPECT_EQ(tick(), "4 age 1.0 tick 1");
}

TEST_F(Freshness, APortThatNeedsAValueNamesTheKeyAndItsAge) {
  start("Needs", {{"at", Ref{"example.fix"}}});
  EXPECT_EQ(tick(), "input port 'at' has no value: key 'example.fix' was never written");
  engine->push("example.fix", 7.0);
  start("Needs", {{"at", Ref{"example.fix"}}});
  EXPECT_EQ(tick(), "");
  tick();
  EXPECT_EQ(tick(),
            "input port 'at' has no value: key 'example.fix' was written 2.00 s ago and is good "
            "for 1.5 s");
}

TEST_F(Freshness, ANodeActsOnEachFixOnceAndFailsWhenTheyStop) {
  start("CountFixes", {{"count", Ref{"count"}}});
  tick();
  EXPECT_FALSE(keys.contains("count"));
  engine->push("example.fix", 7.0);
  tick();
  tick();
  EXPECT_EQ(keys.at("count"), Value{1});
  engine->push("example.fix", 7.0);
  tick();
  EXPECT_EQ(keys.at("count"), Value{2});
  tick();
  EXPECT_EQ(tick(), "no fix for 2.0 s");
  EXPECT_EQ(result, Status::Failure);
}

TEST_F(Freshness, EachRunCountsFromNothingAndTakesTheFixItFinds) {
  start("Again", {}, {{.type = "CountFixes", .ports = {{"count", Ref{"count"}}}, .children = {}}});
  engine->push("example.fix", 7.0);
  tick();
  engine->push("example.fix", 7.0);
  tick();
  EXPECT_EQ(keys.at("count"), Value{2});
  tick();
  EXPECT_EQ(tick(), "no fix for 2.0 s");  // the run ends
  engine->push("example.fix", 7.0);
  tick();
  EXPECT_EQ(keys.at("count"), Value{1});
}

TEST_F(Freshness, ALiteralThatALiveEditChangesIsNewAgain) {
  start("CountFixes", {{"fix", 7.0}, {"count", Ref{"count"}}});
  tick();
  tick();
  EXPECT_EQ(keys.at("count"), Value{1});
  ASSERT_TRUE(engine->edit(compiled("CountFixes", {{"fix", 9.0}, {"count", Ref{"count"}}})));
  tick();
  tick();
  EXPECT_EQ(keys.at("count"), Value{2});
}

TEST_F(Freshness, ABatchGivesEveryPingToOneTick) {
  start("Sum", {});
  double sent = 0;
  {
    const std::jthread pinging{[this, &sent] {
      for (int ping = 1; ping <= 5000; ++ping) {
        sonar->heard(ping);
        sent += ping;
      }
    }};
    for (int ticks = 0; ticks < 50; ++ticks) {
      tick();
    }
  }
  tick();  // sends what is left
  tick();
  EXPECT_EQ(keys.at("total"), Value{sent});
  tick();
  EXPECT_EQ(keys.at("total"), Value{sent});  // and gives none again
}
}  // namespace
