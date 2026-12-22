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

// A payload that takes `takes` seconds to come on, and breaks at `breaks`. A silent one reports
// only while it is on.
struct Payload : Io {
  Payload(Ingest& target, const Settings& settings)
      : ingest{&target},
        takes{std::get<double>(settings.at("takes"))},
        breaks{std::get<double>(settings.at("breaks"))},
        silent{std::get<bool>(settings.at("silent"))} {
    report(false);
  }
  void send(const Commands& commands) override {
    const Value* enable = commands.get("payload.enable");
    if (enable == nullptr || !std::get<bool>(*enable)) {
      since.reset();
    } else if (!since) {
      since = commands.now();
    }
    report(since && commands.now() - *since >= takes && commands.now() < breaks);
  }
  void report(bool active) const {
    if (active || !silent) {
      ingest->push("payload.active", active);
    }
  }
  Ingest* ingest;
  double takes;
  double breaks;
  bool silent;
  std::optional<double> since;  // when it was told to come on
};

// What the payload runs beside: a leg of three seconds.
class Leg : public Action {
 public:
  Status on_start(TickContext& ctx) override {
    started_ = ctx.now();
    return Status::Running;
  }
  Status on_tick(TickContext& ctx) override {
    return ctx.now() - started_ < 3 ? Status::Running : Status::Success;
  }

 private:
  double started_ = 0;
};

constexpr double kNever = std::numeric_limits<double>::infinity();

struct PayloadTest : testing::Test {
  PayloadTest() {
    poseidon_register(registry);
    add_composites(registry);
    registry.add<Leg>("Leg", "Three seconds.");
    registry.add(IoManifest{.name = "payload",
                            .description = "A payload and nothing else.",
                            .telemetry = marine::payload().telemetry,
                            .commands = marine::payload().commands,
                            .make = [](Ingest& ingest, const Settings& settings) {
                              return std::make_unique<Payload>(ingest, settings);
                            }});
  }
  void start(NodeDef root, double takes, double breaks = kNever, bool silent = false) {
    engine = std::make_unique<Engine>(
        registry,
        [this](double /*now*/, const std::vector<Event>& events) {
          for (const Event& event : events) {
            if (const auto* written = std::get_if<KeyWritten>(&event)) {
              seen.insert_or_assign(written->key, std::get<bool>(*written->value));
            } else if (const auto* fault = std::get_if<Fault>(&event)) {
              faults.push_back(fault->what);
            }
          }
        },
        std::map<std::string, Settings, std::less<>>{
            {"payload", {{"takes", takes}, {"breaks", breaks}, {"silent", silent}}}});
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

  Registry registry;
  std::map<std::string, bool, std::less<>> seen;  // the latest value of each key
  std::vector<std::string> faults;
  std::unique_ptr<Engine> engine;
  int ticks = 0;
};

NodeDef run_payload(double within) {
  return {.type = "RunPayload", .ports = {{"within", within}}, .children = {}};
}
NodeDef beside_a_leg(double within) {
  return {.type = "Parallel",
          .ports = {{"successes", 1}},
          .children = {run_payload(within), {.type = "Leg", .ports = {}, .children = {}}}};
}

TEST_F(PayloadTest, IsOnForTheLegItRunsBesideAndGoesOffAfterIt) {
  start(beside_a_leg(2), 1);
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

TEST_F(PayloadTest, FailsWhenThePayloadDoesNotComeOnInTime) {
  start(run_payload(2), 3);
  EXPECT_EQ(run(1.9), Status::Running);
  EXPECT_EQ(run(1), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 2.1, 0.15);
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 2 s"});
}

TEST_F(PayloadTest, FailsWhenThePayloadGoesOffAndStaysOff) {
  start(run_payload(2), 0, 10);
  EXPECT_EQ(run(11.5), Status::Running);
  EXPECT_EQ(run(5), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 12, 0.25);
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 2 s"});
}

TEST_F(PayloadTest, APayloadThatReportsNothingIsOff) {
  start(run_payload(2), 1, 5, true);
  EXPECT_EQ(run(7.5), Status::Running);  // no word for the first second, nor from the fifth on
  EXPECT_EQ(run(5), Status::Failure);
  EXPECT_NEAR(ticks * 0.1, 5 + marine::kMaxAge + 2, 0.25);  // the last word held for its age
  EXPECT_EQ(faults, std::vector<std::string>{"the payload has been off for 2 s"});
}

TEST_F(PayloadTest, ALegGoesOnWithoutAPayloadThatFailedAndTheFaultSaysSo) {
  start(beside_a_leg(1), kNever);
  EXPECT_EQ(run(5), Status::Success);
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
