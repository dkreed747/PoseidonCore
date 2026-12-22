#include "poseidon/node_test.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
using namespace poseidon;
using Faults = std::vector<std::string>;

// What on_stop gets: a TickContext, and a ReadContext once #222 is merged. Then write that instead.
template <class Context>
Context* given(void (Action::*)(Context&, StopReason));
using StopContext = std::remove_pointer_t<decltype(given(&Action::on_stop))>;

std::string_view above_zero(const Value& value) {
  return std::get<double>(value) > 0 ? "" : "above zero";
}

// Drives until it has gone `distance`, which it counts itself.
struct Drive : Action {
  In<double> distance{this, "distance", "metres", 2.0, above_zero};
  In<double> battery{this, "battery", "0 to 1", Ref{"example.battery"}};
  In<std::optional<double>> limit{this, "limit", "m/s"};
  Out<double> speed{this, "speed", "m/s", Ref{"example.speed"}};
  Out<int> gone{this, "gone", "metres so far"};
  State<int> metres{this};
  State<int> runs{this, 0, Lasts::Mission};
  inline static std::vector<StopReason> stops;

  Status on_start(TickContext& ctx) override {
    ++*runs;
    return on_tick(ctx);
  }
  Status on_tick(TickContext& ctx) override {
    if (battery(ctx) < 0.1) {
      ctx.fault("the battery is low");
      return Status::Running;  // and commands nothing
    }
    speed.set(ctx, limit(ctx).value_or(1));
    gone.set(ctx, ++*metres);
    return *metres < distance(ctx) ? Status::Running : Status::Success;
  }
  void on_stop(StopContext& ctx, StopReason why) override {
    stops.push_back(why);
    if (const auto charge = battery.sample(ctx); charge.value != nullptr && *charge.value > 1) {
      throw std::runtime_error("on_stop threw");
    }
  }
};

struct NodeTestOfDrive : testing::Test {
  NodeTestOfDrive() { Drive::stops.clear(); }
  NodeTest<Drive> node;
};

TEST_F(NodeTestOfDrive, APortLeftAloneHasItsDefaultAndAKeyHasNoValueUntilItIsSet) {
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(),
            Faults{"input port 'battery' has no value: key 'example.battery' was never written"});
  node.set("battery", 1);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_DOUBLE_EQ(node.get<double>("speed"), 1);
  node.set("limit", 0.5);
  EXPECT_EQ(node.tick(), Status::Success);  // 2 m, the default
  EXPECT_DOUBLE_EQ(node.get<double>("speed"), 0.5);
}

TEST_F(NodeTestOfDrive, AValueTheChecksRefuseFailsTheNodeLikeAKeysValueDoes) {
  node.set("battery", 1.0);
  node.set("distance", -1.0);
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(), Faults{"input port 'distance' must be above zero"});
}

TEST_F(NodeTestOfDrive, AnOutputIsWhatTheLastTickWrote) {
  node.set("battery", 1.0);
  EXPECT_FALSE(node.wrote("speed"));
  node.tick();
  EXPECT_TRUE(node.wrote("speed"));
  node.set("battery", 0.05);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_FALSE(node.wrote("speed"));
  EXPECT_THROW(static_cast<void>(node.get<double>("speed")), std::logic_error);
  EXPECT_EQ(node.faults(), Faults{"the battery is low"});
}

TEST_F(NodeTestOfDrive, ANodeThatEndedOrWasStoppedStartsANewRun) {
  node.set("battery", 1.0);
  node.tick();
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 2);
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 1);
  node.stop();
  node.stop();  // not running: nothing to stop
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 1);
  EXPECT_EQ(Drive::stops, (std::vector{StopReason::Completed, StopReason::Preempted}));
}

TEST_F(NodeTestOfDrive, AfterAnEditItGoesOnWithItsState) {
  node.set("battery", 1.0);
  node.tick();
  node.stop(StopReason::Edited);
  node.set("distance", 3.0);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.get<int>("gone"), 2);
}

TEST_F(NodeTestOfDrive, AThrowFromAStopIsAFault) {
  node.set("battery", 2.0);
  node.tick();
  node.stop();
  EXPECT_EQ(node.faults(), Faults{"on_stop threw"});
}

TEST_F(NodeTestOfDrive, AMistakeInTheTestThrowsAndSaysWhatTheNodeHas) {
  const auto said = [](const auto& call) -> std::string {
    try {
      call();
    } catch (const std::exception& error) {
      return error.what();
    }
    return "";
  };
  EXPECT_EQ(said([&] { node.set("batery", 1.0); }),
            "the node has no input port 'batery', only: distance, battery, limit");
  EXPECT_EQ(said([&] { node.set("speed", 1.0); }),
            "the node has no input port 'speed', only: distance, battery, limit");
  EXPECT_EQ(said([&] { static_cast<void>(node.wrote("battery")); }),
            "the node has no output port 'battery', only: speed, gone");
  EXPECT_EQ(said([&] { node.set("battery", "full"); }),
            "input port 'battery' holds \"full\", not the float wanted");
  node.set("battery", 1.0);
  node.tick();
  EXPECT_EQ(said([&] { static_cast<void>(node.get<int>("speed")); }),
            "output port 'speed' holds a float, not the int wanted");
}

TEST(NodeTest, AValueAgesUntilItIsSetAgainAndExpireTakesItAway) {
  struct Watch : Condition {
    In<double> fix{this, "fix", "", Ref{"example.fix"}};
    In<double> literal{this, "literal", "", 1.0};
    Out<double> age{this, "age", ""};
    Out<int> tick{this, "tick", ""};
    Out<bool> always_fresh{this, "always_fresh", ""};
    bool evaluate(TickContext& ctx) override {
      const auto now = fix.sample(ctx);
      const auto fixed = literal.sample(ctx);
      age.set(ctx, now.age);
      tick.set(ctx, static_cast<int>(now.tick));
      always_fresh.set(ctx, fixed.age == 0 && fixed.tick == 1);
      return now.value != nullptr && now.bound;
    }
  };
  NodeTest<Watch> node;
  EXPECT_EQ(node.tick(), Status::Failure);  // never written
  EXPECT_EQ(node.get<int>("tick"), 0);
  node.set("fix", 5.0);
  EXPECT_EQ(node.tick(3), Status::Success);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 0);
  EXPECT_EQ(node.get<int>("tick"), 2);
  EXPECT_EQ(node.tick(3), Status::Success);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 3);
  EXPECT_EQ(node.get<int>("tick"), 2);
  EXPECT_TRUE(node.get<bool>("always_fresh"));
  node.expire("fix");
  EXPECT_EQ(node.tick(3), Status::Failure);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 6);
}

TEST(NodeTest, ACommandIsWrittenOnceInATick) {
  struct Twice : Condition {
    Out<double> own{this, "own", ""};
    Out<double> speed{this, "speed", "", Ref{"example.speed"}};
    bool evaluate(TickContext& ctx) override {
      own.set(ctx, 1);
      own.set(ctx, 2);
      speed.set(ctx, 1);
      speed.set(ctx, 2);
      return true;
    }
  };
  NodeTest<Twice> node;
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_DOUBLE_EQ(node.get<double>("own"), 2);
  EXPECT_EQ(node.faults(), Faults{"command key 'example.speed' was written twice in one tick"});
}

// docs: decorator
// Fails once its child has run for longer than `seconds`.
class TimeLimit : public Decorator {
 public:
  Status tick(TickContext& ctx) override {
    started_ = started_.value_or(ctx.now());
    const bool over = ctx.now() - *started_ > seconds_(ctx);
    const Status status = over ? Status::Failure : ctx.tick_child(0);
    if (status != Status::Running) {
      started_.reset();
    }
    return status;
  }

 private:
  In<double> seconds_{this, "seconds", "The longest the child may run."};
  std::optional<double> started_;
};

TEST(TimeLimit, FailsWithoutTickingAChildThatTookTooLong) {
  NodeTest<TimeLimit> node;
  node.set("seconds", 10);
  node.children({Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(9), Status::Running);  // 9 seconds later
  EXPECT_EQ(node.tick(9), Status::Failure);
  EXPECT_EQ(node.child_ticks(0), 2);
}

TEST(TimeLimit, EndsAsItsChildDoes) {
  NodeTest<TimeLimit> node;
  node.set("seconds", 10);
  node.children({Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  node.children({Status::Success});  // from now on
  EXPECT_EQ(node.tick(), Status::Success);
}
// docs: end decorator

TEST(NodeTest, ADecoratorWithoutItsChildIsAMistakeInTheTest) {
  NodeTest<TimeLimit> node;
  EXPECT_THROW(node.tick(), std::logic_error);
}

TEST(NodeTest, AChildsResultIsKeptForTheRunOfItsParent) {
  // Runs each child to its end, one after the other.
  struct InTurn : Composite {
    Status tick(TickContext& ctx) override {
      for (std::size_t child = 0; child < ctx.child_count(); ++child) {
        if (!ctx.child_result(child) && ctx.tick_child(child) == Status::Running) {
          return Status::Running;
        }
      }
      return Status::Success;
    }
  };
  NodeTest<InTurn> node;
  node.children({Status::Failure, Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.child_ticks(0), 1);
  EXPECT_EQ(node.child_ticks(1), 2);
  node.children({Status::Failure, Status::Success, Status::Success});
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_EQ(node.child_ticks(2), 1);
  EXPECT_EQ(node.tick(), Status::Success);  // a new run, so every child runs again
  EXPECT_EQ(node.child_ticks(0), 2);
}

TEST(NodeTest, ANodeTheCoreWouldRefuseAtLoadIsRefused) {
  struct Wrong : Condition {
    In<double> size{this, "size", "", -1.0, above_zero};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  EXPECT_THROW(NodeTest<Wrong>{}, std::invalid_argument);
}
}  // namespace
