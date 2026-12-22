#include "../src/winch.cpp"  // NOLINT(bugprone-suspicious-include): the nodes are private to it

#include <gtest/gtest.h>

#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/node_test.hpp"

namespace {
using poseidon::NodeTest;
using poseidon::StopReason;

// docs: behavior
TEST(MoveCable, WindsOutSlowsDownAndStops) {
  NodeTest<MoveCable> node;
  node.set("to", 5);
  node.set("cable", 0);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_DOUBLE_EQ(node.get<double>("command"), 0.5);

  node.set("cable", 4.75);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_DOUBLE_EQ(node.get<double>("command"), 0.25);

  node.set("cable", 5);
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_DOUBLE_EQ(node.get<double>("command"), 0);
}

TEST(MoveCable, FailsWithAFaultWhenTheWinchIsSilent) {
  NodeTest<MoveCable> node;
  node.set("to", 5);
  node.expire("cable");
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults().size(), 1);
  EXPECT_FALSE(node.wrote("command"));
}
// docs: end behavior

// docs: fresh
TEST(WinchAnswers, FailsOnceTheLastWordIsTooOld) {
  NodeTest<WinchAnswers> node;
  node.set("cable", 3);
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_EQ(node.tick(0.4), Status::Success);
  EXPECT_EQ(node.tick(0.2), Status::Failure);  // 0.6 s old: a value, but not fresh
  node.expire("cable");
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_TRUE(node.faults().empty());  // no value is an answer here
}
// docs: end fresh

// docs: progress
TEST(Soak, CountsOnlyTheTimeItRan) {
  NodeTest<Soak> node;
  node.set("seconds", 10);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(6), Status::Running);

  node.stop(StopReason::Edited);               // on_start comes next, and soaked_ is still 6
  EXPECT_EQ(node.tick(100), Status::Running);  // the time between does not count
  EXPECT_EQ(node.tick(4), Status::Success);
}

TEST(Soak, StartsAgainFromZeroInItsNextRun) {
  NodeTest<Soak> node;
  node.set("seconds", 10);
  node.tick();
  node.tick(6);
  node.stop(StopReason::Preempted);
  node.tick();
  EXPECT_EQ(node.tick(6), Status::Running);
}
// docs: end progress

// docs: resume
TEST(Soak, GoesOnWhereItWasWhenItsMissionResumes) {
  NodeTest<Soak> node;
  node.set("seconds", 10);
  node.tick();
  node.tick(6);

  node.resume();  // a new Soak, whose soaked_ is still 6
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(4), Status::Success);
}
// docs: end resume

// docs: io
// Stands in for the Core: what the Io pushed, and what the mission commands.
struct FakeCore : poseidon::Ingest, poseidon::Commands {
  std::map<std::string, poseidon::Value, std::less<>> pushed;
  std::map<std::string, poseidon::Value, std::less<>> commanded;
  double time = 0;

  void push(std::string_view key, poseidon::Value value) override {
    pushed.insert_or_assign(std::string{key}, std::move(value));
  }
  [[nodiscard]] const poseidon::Value* get(std::string_view key) const override {
    const auto found = commanded.find(key);
    return found == commanded.end() ? nullptr : &found->second;
  }
  [[nodiscard]] double now() const override { return time; }
};

TEST(WinchIo, HasAValueBeforeTheFirstTick) {
  FakeCore core;
  const WinchIo adapter{core, {}};
  EXPECT_EQ(core.pushed.at("winch.cable"), poseidon::Value{0.0});
}

TEST(WinchIo, WindsAsCommandedAndStopsWhenNobodyCommands) {
  FakeCore core;
  WinchIo adapter{core, {{"max_speed", 2.0}}};
  core.commanded["winch.speed"] = 9.0;
  adapter.send(core);
  EXPECT_DOUBLE_EQ(adapter.winch().speed, 2);  // no faster than its setting

  core.time = 3;
  core.commanded.clear();
  adapter.send(core);
  EXPECT_DOUBLE_EQ(adapter.winch().speed, 0);
  EXPECT_EQ(core.pushed.at("winch.cable"), poseidon::Value{6.0});

  core.commanded["winch.speed"] = std::numeric_limits<double>::quiet_NaN();
  adapter.send(core);
  EXPECT_DOUBLE_EQ(adapter.winch().speed, 0);
}

TEST(WinchIo, PushesNothingWhileTheWinchIsSilent) {
  FakeCore core;
  WinchIo adapter{core, {}};
  core.pushed.clear();
  adapter.winch().plugged_in = false;
  adapter.send(core);
  EXPECT_TRUE(core.pushed.empty());
}

TEST(WinchIo, RefusesASettingItCannotUse) {
  FakeCore core;
  EXPECT_THROW((WinchIo{core, {{"max_speed", -1.0}}}), std::invalid_argument);
  EXPECT_THROW((WinchIo{core, {{"top_speed", 1.0}}}), std::invalid_argument);
}
// docs: end io
}  // namespace
