#include "poseidon/node_test.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace poseidon;
using Faults = std::vector<std::string>;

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
  Out<int> started{this, "runs", "how often it has started"};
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
    started.set(ctx, *runs);
    return *metres < distance(ctx) ? Status::Running : Status::Success;
  }
  void on_stop(ReadContext& ctx, StopReason why) override {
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

TEST_F(NodeTestOfDrive, AResumedNodeGoesOnWithItsStateHoweverItWasInterrupted) {
  node.set("battery", 1.0);
  node.set("distance", 9.0);
  node.tick();
  node.resume();  // while Running
  EXPECT_FALSE(node.wrote("gone"));
  EXPECT_TRUE(Drive::stops.empty());
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 2);
  EXPECT_EQ(node.get<int>("runs"), 2);  // on_start ran, in a new object
  node.stop();
  node.resume();
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 3);
  node.expire("battery");
  EXPECT_EQ(node.tick(), Status::Failure);
  node.resume();
  node.resume();  // before a tick, it changes nothing
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults().back(),  // no longer an age: nobody wrote it since the restart
            "input port 'battery' has no value: key 'example.battery' was never written");
  node.resume();
  node.set("battery", 1.0);
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 4);
}

TEST_F(NodeTestOfDrive, AStopBeforeTheFirstTickOfAResumedNodeStopsNothing) {
  node.set("battery", 1.0);
  node.set("distance", 9.0);
  node.tick();
  node.resume();
  node.stop();  // the new node has not run
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 2);
}

// Succeeds if the device was free when it was made.
struct Holds : Condition {
  inline static std::weak_ptr<int> in_use;
  bool was_free = in_use.expired();
  std::shared_ptr<int> device = std::make_shared<int>();
  bool evaluate(TickContext& /*ctx*/) override {
    in_use = device;
    return was_free;
  }
};

TEST(NodeTest, TheOldNodeLetsGoOfItsDeviceBeforeTheResumedOneIsMade) {
  NodeTest<Holds> node;
  EXPECT_EQ(node.tick(), Status::Success);
  node.resume();
  EXPECT_EQ(node.tick(), Status::Success);
}

TEST_F(NodeTestOfDrive, AResumedNodeThatHadSucceededStartsANewRun) {
  node.set("battery", 1.0);
  node.tick();
  EXPECT_EQ(node.tick(), Status::Success);
  node.resume();
  node.tick();
  EXPECT_EQ(node.get<int>("gone"), 1);
  EXPECT_EQ(node.get<int>("runs"), 2);  // which lasts the mission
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
            "the node has no output port 'battery', only: speed, gone, runs");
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
  const int written = node.get<int>("tick");
  EXPECT_GT(written, 1000);
  EXPECT_EQ(node.get<int>("tick"), written);
  EXPECT_EQ(node.tick(3), Status::Success);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 3);
  EXPECT_EQ(node.get<int>("tick"), written);
  EXPECT_TRUE(node.get<bool>("always_fresh"));
  node.expire("fix");
  EXPECT_EQ(node.tick(3), Status::Failure);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 6);
}

TEST(NodeTest, AResumeHasAnotherClockAndItsValuesAnew) {
  // Wrong on purpose: neither a time nor a tick means anything after a restart.
  struct Keeps : Action {
    In<double> fix{this, "fix", "", Ref{"example.fix"}};
    Out<double> since{this, "since", ""};
    Out<double> age{this, "age", ""};
    Out<bool> news{this, "news", ""};
    State<double> started{this};
    State<std::uint64_t> last{this};
    Status on_tick(TickContext& ctx) override {
      const auto now = fix.sample(ctx);
      if (*started == 0) {
        *started = ctx.now();
      }
      since.set(ctx, ctx.now() - *started);
      age.set(ctx, now.age);
      news.set(ctx, now.tick != *last);
      *last = now.tick;
      return Status::Running;
    }
  };
  NodeTest<Keeps> node;
  node.set("fix", 5.0);
  node.tick();
  EXPECT_TRUE(node.get<bool>("news"));
  node.tick(5);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 5);
  node.resume();
  node.tick(5);
  EXPECT_LT(node.get<double>("since"), 0);
  EXPECT_DOUBLE_EQ(node.get<double>("age"), 0);
  EXPECT_FALSE(node.get<bool>("news"));  // it takes the new value for the one it had
}

enum class Gear : std::uint8_t { Low, High, Broken };
POSEIDON_ENUM(Gear, "example.Gear", Low, High)

TEST(NodeTest, AStateThatCannotBeSavedIsAFaultAndResumesAsDeclared) {
  struct Shift : Action {
    Out<bool> high{this, "high", ""};
    State<Gear> gear{this, Gear::High};
    Status on_tick(TickContext& ctx) override {
      high.set(ctx, *gear == Gear::High);
      *gear = Gear::Broken;
      return Status::Running;
    }
  };
  NodeTest<Shift> node;
  node.tick();
  node.resume();
  ASSERT_EQ(node.faults().size(), 1);
  EXPECT_TRUE(node.faults().front().starts_with("a State cannot be saved: "));
  node.tick();
  EXPECT_TRUE(node.get<bool>("high"));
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

TEST(NodeTest, TwoPortsWithOneCommandKeyAreTwoWritesOfIt) {
  struct Both : Condition {
    Out<double> one{this, "one", "", Ref{"example.speed"}};
    Out<double> two{this, "two", "", Ref{"example.speed"}};
    bool evaluate(TickContext& ctx) override {
      one.set(ctx, 1);
      two.set(ctx, 1);
      return true;
    }
  };
  NodeTest<Both> node;
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(), Faults{"command key 'example.speed' was written twice in one tick"});
}

// What a stop sees of the last tick: the clock has moved on, and so has every lent value.
struct Keeper : Action {
  In<std::string> name{this, "name", ""};
  double ticked = 0;
  const std::string* lent = nullptr;
  inline static double later = 0;
  inline static bool moved = false;
  Status on_tick(TickContext& ctx) override {
    ticked = ctx.now();
    lent = &name(ctx);
    return Status::Running;
  }
  void on_stop(ReadContext& ctx, StopReason /*why*/) override {
    later = ctx.now() - ticked;
    moved = lent != &name(ctx);
  }
};

TEST(NodeTest, AStopComesInALaterTick) {
  NodeTest<Keeper> node;
  node.set("name", "sonar");
  node.tick();
  node.stop();
  EXPECT_NEAR(Keeper::later, 0.1, 1e-9);
  EXPECT_TRUE(Keeper::moved);
}

TEST(NodeTest, TheClockIsFarFromZeroWhenAMissionStarts) {
  struct Clock : Condition {
    Out<double> now{this, "now", ""};
    bool evaluate(TickContext& ctx) override {
      now.set(ctx, ctx.now());
      return true;
    }
  };
  NodeTest<Clock> node;
  node.tick();
  EXPECT_GT(node.get<double>("now"), 600);
}

TEST(NodeTest, ARequiredPortIsSetBeforeATickAsTheCoreAsks) {
  struct Named : Condition {
    In<std::string> name{this, "name", ""};
    bool evaluate(TickContext& ctx) override { return !name(ctx).empty(); }
  };
  NodeTest<Named> node;
  EXPECT_THROW(node.tick(), std::logic_error);
  node.expire("name");  // bound to a key that has no value
  EXPECT_EQ(node.tick(), Status::Failure);
  EXPECT_EQ(node.faults(), Faults{"input port 'name' has no value: key 'name' was never written"});
}

TEST(NodeTest, ANodeHasTheChildrenItsKindTakes) {
  struct All : Composite {
    Status tick(TickContext& /*ctx*/) override { return Status::Success; }
  };
  NodeTest<All> composite;
  EXPECT_THROW(composite.tick(), std::logic_error);
  NodeTest<Keeper> action;
  action.set("name", "sonar");
  action.children({Status::Success});
  EXPECT_THROW(action.tick(), std::logic_error);
}

TEST(NodeTest, AChildThatIsNotThereIsAMistakeInTheTest) {
  struct Pass : Decorator {
    Status tick(TickContext& ctx) override { return ctx.tick_child(0); }
  };
  NodeTest<Pass> node;
  EXPECT_THROW(node.tick(), std::logic_error);
  node.children({Status::Success});
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_THROW(static_cast<void>(node.child_ticks(1)), std::invalid_argument);
}

TEST(NodeTest, AStatusAndAStopReasonPrintAsTheirNames) {
  EXPECT_EQ(testing::PrintToString(std::vector{Status::Success, Status::Failure, Status::Running}),
            "{ Success, Failure, Running }");
  EXPECT_EQ(testing::PrintToString(std::vector{StopReason::Completed, StopReason::Preempted,
                                               StopReason::MissionStopped, StopReason::Edited}),
            "{ Completed, Preempted, MissionStopped, Edited }");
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

TEST(NodeTest, AResumedParentKeepsItsChildrensResultsAndRunsFailedOnesAgainIfItFailed) {
  // Fails once a child has, when all have ended.
  struct Every : Composite {
    Status tick(TickContext& ctx) override {
      bool running = false;
      bool failed = false;
      for (std::size_t child = 0; child < ctx.child_count(); ++child) {
        const auto ended = ctx.child_result(child);
        const Status status = ended ? *ended : ctx.tick_child(child);
        running = running || status == Status::Running;
        failed = failed || status == Status::Failure;
      }
      if (running) {
        return Status::Running;
      }
      return failed ? Status::Failure : Status::Success;
    }
  };
  NodeTest<Every> node;
  node.children({Status::Success, Status::Failure, Status::Running});
  EXPECT_EQ(node.tick(), Status::Running);
  node.resume();
  EXPECT_EQ(node.tick(), Status::Running);
  EXPECT_EQ(node.child_ticks(0), 1);
  EXPECT_EQ(node.child_ticks(1), 1);
  EXPECT_EQ(node.child_ticks(2), 2);
  node.children({Status::Success, Status::Failure, Status::Success});
  EXPECT_EQ(node.tick(), Status::Failure);
  node.resume();
  node.children({Status::Success, Status::Success, Status::Success});
  EXPECT_EQ(node.tick(), Status::Success);
  EXPECT_EQ(node.child_ticks(0), 1);
  EXPECT_EQ(node.child_ticks(1), 2);
  EXPECT_EQ(node.child_ticks(2), 3);
}

TEST(NodeTest, ANodeTheCoreWouldRefuseAtLoadIsRefused) {
  struct Wrong : Condition {
    In<double> size{this, "size", "", -1.0, above_zero};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  EXPECT_THROW(NodeTest<Wrong>{}, std::invalid_argument);
}
}  // namespace
