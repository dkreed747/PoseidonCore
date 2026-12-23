#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

namespace {
using namespace poseidon;

constexpr double kDiveRate = 0.5;

struct DepthSensor : Io {
  DepthSensor(Ingest& ingest, const double& depth) : ingest_{&ingest}, depth_{&depth} { report(); }
  void send(const Commands& /*commands*/) override { report(); }
  void report() const { ingest_->push("nav.depth", *depth_); }
  Ingest* ingest_;
  const double* depth_;
};

struct Autopilot : Io {
  explicit Autopilot(double& depth) : depth_{&depth} {}
  void send(const Commands& commands) override {
    const Value* setpoint = commands.get("autopilot.depth");
    const double wanted = setpoint != nullptr ? std::get<double>(*setpoint) : 0;
    *depth_ += std::clamp(wanted - *depth_, -kDiveRate, kDiveRate);
  }
  double* depth_;
};

struct DiveTo : Action {
  In<double> to{this, "to", "Metres"};
  In<double> depth{this, "depth", "Metres", Ref{"nav.depth"}};
  Out<double> setpoint{this, "setpoint", "Metres", Ref{"autopilot.depth"}};
  Status on_tick(TickContext& ctx) override {
    if (std::abs(depth(ctx) - to(ctx)) < 0.1) {
      return Status::Success;
    }
    setpoint.set(ctx, to(ctx));
    return Status::Running;
  }
};

IoManifest idle(std::string name, marine::Keys keys) {
  return {.name = std::move(name),
          .description = "",
          .telemetry = std::move(keys.telemetry),
          .commands = std::move(keys.commands),
          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
            return std::make_unique<Io>();
          }};
}

struct SmallIos : testing::Test {
  SmallIos() {
    add_composites(registry);
    registry.add<DiveTo>("DiveTo", "");
    IoManifest sensor = idle("sensor", {.telemetry = uuv::depth().telemetry, .commands = {}});
    sensor.make = [this](Ingest& ingest, const Settings& /*settings*/) {
      return std::make_unique<DepthSensor>(ingest, depth);
    };
    registry.add(std::move(sensor));
  }
  void add_autopilot() {
    IoManifest autopilot =
        idle("autopilot", marine::autopilot() +
                              marine::Keys{.telemetry = {}, .commands = uuv::depth().commands});
    autopilot.make = [this](Ingest& /*ingest*/, const Settings& /*settings*/) {
      return std::make_unique<Autopilot>(depth);
    };
    registry.add(std::move(autopilot));
  }
  [[nodiscard]] auto mission() const {
    const auto dive = [](double metres) {
      return NodeDef{.type = "DiveTo", .ports = {{"to", metres}}, .children = {}};
    };
    return compile({.name = "dive",
                    .keys = {},
                    .root = {.type = "Sequence", .ports = {}, .children = {dive(3), dive(1)}}},
                   registry);
  }

  Registry registry;
  double depth = 0;
};

TEST_F(SmallIos, AMissionFliesOnAnInputIoAndAnOutputIo) {
  add_autopilot();
  EXPECT_EQ(unprovided(registry), std::vector<std::string>{});
  auto tree = mission();
  ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());

  std::vector<std::string> faults;
  Engine engine{registry, [&faults](double /*now*/, const std::vector<Event>& events) {
                  for (const Event& event : events) {
                    if (const auto* fault = std::get_if<Fault>(&event)) {
                      faults.push_back(fault->what);
                    }
                  }
                }};
  engine.start(*std::move(tree));
  std::optional<Status> status = Status::Running;
  double deepest = 0;
  for (int tick = 1; tick < 100 && status == Status::Running; ++tick) {
    status = engine.tick(tick * 0.1);
    deepest = std::max(deepest, depth);
  }
  EXPECT_EQ(status, Status::Success) << testing::PrintToString(faults);
  EXPECT_NEAR(deepest, 3, 0.1);
  EXPECT_NEAR(depth, 1, 0.1);
}

TEST_F(SmallIos, AServiceNoIoProvidesIsNamedAtStartupAndRefusedInAMission) {
  EXPECT_EQ(unprovided(registry),
            std::vector<std::string>{"no Io declares 'autopilot.depth': DiveTo.setpoint"});
  const auto tree = mission();
  ASSERT_FALSE(tree.has_value());
  EXPECT_TRUE(testing::PrintToString(tree.error()).contains("autopilot.depth"));
}

TEST_F(SmallIos, TwoIosCannotProvideTheSameKey) {
  registry.add(idle("whole", uuv::platform()));
  EXPECT_THROW(Engine{registry}, std::invalid_argument);
}

TEST(Domain, NoKeyIsInTwoServices) {
  Registry registry;
  registry.add(idle("whole", uuv::platform()));
  EXPECT_NO_THROW(Engine{registry});
}

}  // namespace
