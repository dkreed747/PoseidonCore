#include <gtest/gtest.h>

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;

// The smallest TickContext: ports are a map, and there are no children.
struct FakeContext : TickContext {
  std::map<std::string, Value, std::less<>> ports;
  std::vector<std::string> faults;

  [[nodiscard]] const Value* input(std::string_view port) const override {
    const auto found = ports.find(port);
    return found == ports.end() ? nullptr : &found->second;
  }
  void output(std::string_view port, Value value) override {
    ports.insert_or_assign(std::string{port}, std::move(value));
  }
  [[nodiscard]] double now() const override { return 0; }
  void fault(std::string_view what) override { faults.emplace_back(what); }
  [[nodiscard]] std::size_t child_count() const override { return 0; }
  Status tick_child(std::size_t /*index*/) override { return Status::Failure; }
};

// Counts down from its `ticks` port, writing what is left to `left`.
struct Countdown : Action {
  std::int64_t left = 0;
  std::vector<StopReason> stops;

  Status on_start(TickContext& ctx) override {
    left = ctx.get<std::int64_t>("ticks");
    return left > 0 ? Status::Running : Status::Success;
  }
  Status on_tick(TickContext& ctx) override {
    ctx.output("left", --left);
    return left > 0 ? Status::Running : Status::Success;
  }
  void on_stop(TickContext& /*ctx*/, StopReason why) override { stops.push_back(why); }
};

TEST(Action, StartsTicksAndStopsOnceWhenItCompletes) {
  FakeContext ctx;
  ctx.ports["ticks"] = std::int64_t{2};
  Countdown action;
  EXPECT_EQ(action.tick(ctx), Status::Running);
  EXPECT_EQ(action.tick(ctx), Status::Running);
  EXPECT_TRUE(action.stops.empty());
  EXPECT_EQ(action.tick(ctx), Status::Success);
  EXPECT_EQ(ctx.ports["left"], Value{std::int64_t{0}});
  EXPECT_EQ(action.stops, std::vector{StopReason::Completed});
}

TEST(Action, StopsOnceWithTheReasonWhenPreemptedAndRestartsAfter) {
  FakeContext ctx;
  ctx.ports["ticks"] = std::int64_t{5};
  Countdown action;
  action.tick(ctx);
  action.stop(ctx, StopReason::Preempted);
  action.stop(ctx, StopReason::Preempted);  // not running: no second on_stop
  EXPECT_EQ(action.stops, std::vector{StopReason::Preempted});
  action.tick(ctx);
  EXPECT_EQ(action.left, 5);  // on_start ran again
}

TEST(Action, AStartThatThrowsStillGetsItsStop) {
  FakeContext ctx;  // no `ticks` port, so get throws
  Countdown action;
  EXPECT_THROW(action.tick(ctx), std::runtime_error);
  action.stop(ctx, StopReason::Completed);
  EXPECT_EQ(action.stops.size(), 1);
}

TEST(Condition, MapsBoolToStatus) {
  struct IsSet : Condition {
    bool evaluate(TickContext& ctx) override { return ctx.input("flag") != nullptr; }
  };
  FakeContext ctx;
  IsSet condition;
  EXPECT_EQ(condition.tick(ctx), Status::Failure);
  ctx.ports["flag"] = true;
  EXPECT_EQ(condition.tick(ctx), Status::Success);
}

TEST(Value, TypesHaveNamesAndOnlyIntWidensToFloat) {
  for (const Type type : {Type::Bool, Type::Int, Type::Float, Type::String, Type::Vec}) {
    EXPECT_EQ(type_from_name(type_name(type)), type);
  }
  EXPECT_FALSE(type_from_name("heading"));
  EXPECT_EQ(type_of(Value{Vec{1, 2}}), Type::Vec);
  EXPECT_EQ(coerce(Value{std::int64_t{3}}, Type::Float), Value{3.0});
  EXPECT_FALSE(coerce(Value{3.5}, Type::Int));
  EXPECT_FALSE(coerce(Value{std::string{"3"}}, Type::Float));
}

NodeManifest countdown(std::string name, Value ticks) {
  return {.name = std::move(name),
          .kind = Kind::Action,
          .description = "Counts down.",
          .ports = {in("ticks", Type::Int, "ticks to run", std::move(ticks)),
                    out("left", Type::Int, "ticks left", Ref{"mission.left"})},
          .make = make<Countdown>};
}

TEST(Registry, FindsNodesAndRejectsDuplicatesAndBadDefaults) {
  Registry registry;
  registry.add(countdown("Countdown", std::int64_t{3}));
  const NodeManifest* found = registry.find_node("Countdown");
  ASSERT_NE(found, nullptr);
  EXPECT_NE(found->make(), nullptr);
  EXPECT_EQ(registry.find_node("Missing"), nullptr);

  EXPECT_THROW(registry.add(countdown("Countdown", std::int64_t{3})), std::invalid_argument);
  EXPECT_THROW(registry.add(countdown("BadDefault", 1.5)), std::invalid_argument);
}

TEST(Registry, RejectsDuplicateAndUnusableIo) {
  Registry registry;
  const auto make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
    return std::make_unique<Io>();
  };
  const auto sim = [&make](std::string name) {
    return IoManifest{.name = std::move(name),
                      .description = "",
                      .telemetry = {telemetry("nav.speed", Type::Float, "m/s")},
                      .commands = {command("cmd.speed", Type::Float, "m/s", 2.0, Value{0.0})},
                      .make = make};
  };
  registry.add(sim("sim"));
  EXPECT_EQ(registry.ios().size(), 1);
  EXPECT_THROW(registry.add(sim("sim")), std::invalid_argument);
  IoManifest unusable = sim("no_factory");
  unusable.make = nullptr;
  EXPECT_THROW(registry.add(std::move(unusable)), std::invalid_argument);
}
}  // namespace
