#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "marine/platform.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/registry.hpp"

extern "C" void poseidon_register(poseidon::Registry& registry);

namespace {
using namespace poseidon;

constexpr double kNever = std::numeric_limits<double>::infinity();

// What the payload does, in seconds. It takes a while to come on, and is broken from `breaks` to
// `mends`. A silent one reports only while it is on.
struct Plan {
  double takes = 0;
  double breaks = kNever;
  double mends = kNever;
  bool silent = false;
};

struct Payload : Io {
  Payload(Ingest& target, const Plan& given) : ingest{&target}, plan{given} { report(false); }
  void send(const Commands& commands) override {
    const Value* enable = commands.get("payload.enable");
    const double now = commands.now();
    if (enable == nullptr || !std::get<bool>(*enable)) {
      since.reset();
    } else if (!since) {
      since = now;
    }
    report(since && now - *since >= plan.takes && (now < plan.breaks || now >= plan.mends));
  }
  void report(bool active) const {
    if (active || !plan.silent) {
      ingest->push("payload.active", active);
    }
  }
  Ingest* ingest;
  Plan plan;
  std::optional<double> since;  // when it was told to come on
};

// What the payload runs beside: a leg of three seconds, which can end in failure.
class Leg : public Action {
 public:
  Status on_start(TickContext& ctx) override {
    started_ = ctx.now();
    return Status::Running;
  }
  Status on_tick(TickContext& ctx) override {
    if (ctx.now() - started_ < 3) {
      return Status::Running;
    }
    return fails_(ctx) ? Status::Failure : Status::Success;
  }

 private:
  In<bool> fails_{this, "fails", "", false};
  double started_ = 0;
};

// Runs its child, but for the time from the second second to the seventh.
class Break : public Decorator {
 public:
  Status tick(TickContext& ctx) override {
    return ctx.now() > 2 && ctx.now() < 7 ? Status::Running : ctx.tick_child(0);
  }
};

struct PayloadTest : testing::Test {
  PayloadTest() {
    poseidon_register(registry);
    add_composites(registry);
    registry.add<Leg>("Leg", "Three seconds.");
    registry.add<Break>("Break", "Five seconds without its child.");
    registry.add(IoManifest{.name = "payload",
                            .description = "A payload and nothing else.",
                            .telemetry = marine::payload().telemetry,
                            .commands = marine::payload().commands,
                            .make = [this](Ingest& ingest, const Settings& /*settings*/) {
                              return std::make_unique<Payload>(ingest, plan);
                            }});
  }
  void start(NodeDef root, const Plan& given) {
    plan = given;
    engine = std::make_unique<Engine>(
        registry, [this](double /*now*/, const std::vector<Event>& events) {
          for (const Event& event : events) {
            if (const auto* written = std::get_if<KeyWritten>(&event)) {
              seen.insert_or_assign(written->key, std::get<bool>(*written->value));
            } else if (const auto* fault = std::get_if<Fault>(&event)) {
              faults.push_back(fault->what);
            }
          }
        });
    auto tree = compile({.name = "test", .keys = {}, .root = std::move(root)}, registry);
    ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    engine->start(*std::move(tree));
  }
  // Ticks at 10 Hz for `seconds`, or until the mission ends.
  std::optional<Status> run(double seconds) {
    std::optional<Status> status = Status::Running;
    for (const int end = ticks + static_cast<int>(std::lround(seconds * 10));
         ticks < end && status == Status::Running;) {
      status = engine->tick(++ticks * 0.1);
    }
    return status;
  }

  Plan plan;
  Registry registry;
  std::map<std::string, bool, std::less<>> seen;  // the latest value of each key
  std::vector<std::string> faults;
  std::unique_ptr<Engine> engine;
  int ticks = 0;
};

NodeDef run_payload(double within) {
  return {.type = "RunPayload", .ports = {{"within", within}}, .children = {}};
}
NodeDef beside_a_leg(double within, bool fails = false) {
  return {.type = "Parallel",
          .ports = {{"successes", 1}, {"failures", 1}},
          .children = {run_payload(within),
                       {.type = "Leg", .ports = {{"fails", fails}}, .children = {}}}};
}

TEST_F(PayloadTest, IsOnForTheLegItRunsBesideAndGoesOffAfterIt) {
  start(beside_a_leg(2), {.takes = 1});
  EXPECT_EQ(run(0.5), Status::Running);
  EXPECT_FALSE(seen.at("payload.active"));  // it takes a second
  EXPECT_EQ(run(2), Status::Running);
  EXPECT_TRUE(seen.at("payload.active"));
  EXPECT_EQ(run(1), Status::Success);
  EXPECT_NEAR(ticks * 0.1, 3.1, 0.15);  // when the leg was done
  for (int idle = 0; idle < 12; ++idle) {
    engine->tick(++ticks * 0.1);
  }
  EXPECT_FALSE(seen.at("payload.active"));
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(PayloadTest, StaysOnFromOneLegToTheNext) {
  start({.type = "Sequence", .ports = {}, .children = {beside_a_leg(2), beside_a_leg(2)}},
        {.takes = 1});
  EXPECT_EQ(run(2), Status::Running);
  while (run(0.1) == Status::Running) {
    EXPECT_TRUE(seen.at("payload.active")) << ticks;
  }
  EXPECT_NEAR(ticks * 0.1, 6.1, 0.15);  // two legs of three seconds
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(PayloadTest, FailsWhenThePayloadDoesNotComeOnInTime) {
  start(run_payload(2), {.takes = 3});
  EXPECT_EQ(run(1.9), Status::Running);
  EXPECT_EQ(run(1), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 2.1, 0.15);
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 2 s"});
}

TEST_F(PayloadTest, FailsWhenThePayloadGoesOffAndStaysOff) {
  start(run_payload(2), {.breaks = 10});
  EXPECT_EQ(run(11.5), Status::Running);
  EXPECT_EQ(run(5), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 12, 0.25);
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 2 s"});
}

TEST_F(PayloadTest, APayloadThatReportsNothingIsOff) {
  // No word before it is on, nor from the fifth second to the eighth.
  start(run_payload(3), {.takes = 1, .breaks = 5, .mends = 8, .silent = true});
  EXPECT_EQ(run(12), Status::Running);
  EXPECT_TRUE(seen.at("payload.active"));
  start(run_payload(3), {.takes = 1, .breaks = 15, .silent = true});
  EXPECT_EQ(run(6.5), Status::Running);
  EXPECT_EQ(run(5), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 15 + marine::kMaxAge + 3, 0.25);  // the last word held for its age
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 3 s"});
}

TEST_F(PayloadTest, HasTheWholeTimeAgainEachTimeItRuns) {
  start({.type = "Break", .ports = {}, .children = {run_payload(2)}}, {.takes = 1});
  EXPECT_EQ(run(10), Status::Running);  // five seconds off between its two runs
  EXPECT_TRUE(seen.at("payload.active"));
  EXPECT_EQ(faults, std::vector<std::string>{});
}

TEST_F(PayloadTest, ALegFailsWithTheDriveOrWithThePayload) {
  start(beside_a_leg(1, true), {});
  EXPECT_EQ(run(10), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 3.1, 0.15);  // when the drive did, though the payload is well
  EXPECT_EQ(faults, std::vector<std::string>{});
  ticks = 0;
  start(beside_a_leg(1), {.takes = kNever});
  EXPECT_EQ(run(10), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 1.2, 0.15);
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 1 s"});
}

TEST_F(PayloadTest, ATimeThatIsNoneIsRefused) {
  for (const double within : {0.0, -1.0, kNever, std::numeric_limits<double>::quiet_NaN()}) {
    const auto tree = compile({.name = "bad", .keys = {}, .root = run_payload(within)}, registry);
    ASSERT_FALSE(tree.has_value()) << within;
    EXPECT_TRUE(tree.error().front().contains("must be a number above zero"))
        << tree.error().front();
  }
}
}  // namespace
