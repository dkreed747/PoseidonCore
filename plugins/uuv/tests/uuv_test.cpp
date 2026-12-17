#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

// A platform made of small Ios, each declaring one service of the domain: the Core's world is the
// union of their keys.
namespace {
using namespace poseidon;

// An output only: what the autopilot was last told.
struct Autopilot : Io {
  explicit Autopilot(std::optional<double>& heading) : heading_{&heading} {}
  void send(const Commands& commands) override {
    const Value* told = commands.get("autopilot.heading");
    *heading_ = told == nullptr ? std::nullopt : std::optional{std::get<double>(*told)};
  }
  std::optional<double>* heading_;
};

// Steers east once it is below 2 m.
struct TurnEastWhenDeep : Action {
  In<uuv::Point> position{this, "position", "", Ref{"nav.position"}};
  Out<double> heading{this, "heading", "Degrees true", Ref{"autopilot.heading"}};
  Status on_tick(TickContext& ctx) override {
    if (position(ctx).depth < 2) {
      return Status::Failure;
    }
    heading.set(ctx, 90.0);
    return Status::Success;
  }
};

struct SmallIos : testing::Test {
  SmallIos() { registry.add<TurnEastWhenDeep>("TurnEastWhenDeep", ""); }
  // An input only: it knows where the vehicle is, and nothing of the autopilot.
  void add_nav() {
    registry.add(IoManifest{.name = "nav",
                            .description = "",
                            .telemetry = uuv::nav().telemetry,
                            .commands = uuv::nav().commands,
                            .make = [](Ingest& ingest, const Settings& /*settings*/) {
                              ingest.push("nav.position",
                                          uuv::Point{.north = 1, .east = 2, .depth = 3});
                              return std::make_unique<Io>();
                            }});
  }
  void add_autopilot() {
    registry.add(IoManifest{.name = "autopilot",
                            .description = "",
                            .telemetry = uuv::autopilot().telemetry,
                            .commands = uuv::autopilot().commands,
                            .make = [this](Ingest& /*ingest*/, const Settings& /*settings*/) {
                              return std::make_unique<Autopilot>(heading);
                            }});
  }
  [[nodiscard]] auto mission() const {
    return compile({.name = "turn",
                    .keys = {},
                    .root = {.type = "TurnEastWhenDeep", .ports = {}, .children = {}}},
                   registry);
  }

  Registry registry;
  std::optional<double> heading;  // what the autopilot Io was last sent
};

TEST_F(SmallIos, ANodeReadsOneIoAndCommandsAnother) {
  add_nav();
  add_autopilot();
  EXPECT_EQ(unprovided(registry), std::vector<std::string>{});
  auto tree = mission();
  ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());

  Engine engine{registry};
  engine.start(*std::move(tree));
  EXPECT_EQ(engine.tick(0.1), Status::Success);
  EXPECT_EQ(heading, 90.0);
}

TEST_F(SmallIos, AServiceNoIoProvidesIsNamedAtStartupAndRefusedInAMission) {
  add_nav();
  EXPECT_EQ(unprovided(registry),
            std::vector<std::string>{"node TurnEastWhenDeep: port 'heading' defaults to key "
                                     "'autopilot.heading', which no Io declares"});
  const auto tree = mission();
  ASSERT_FALSE(tree.has_value());
  EXPECT_TRUE(testing::PrintToString(tree.error()).contains("autopilot.heading"));
}

TEST_F(SmallIos, TwoIosCannotProvideTheSameService) {
  add_nav();
  registry.add(IoManifest{.name = "whole",
                          .description = "",
                          .telemetry = uuv::platform().telemetry,
                          .commands = uuv::platform().commands,
                          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Io>();
                          }});
  EXPECT_THROW(Engine{registry}, std::invalid_argument);
}

TEST(Domain, ThePlatformIsEveryServiceOnce) {
  EXPECT_EQ(uuv::platform().telemetry.size(), 7);
  EXPECT_EQ(uuv::platform().commands.size(), 4);
  Registry registry;
  registry.add(IoManifest{.name = "whole",
                          .description = "",
                          .telemetry = uuv::platform().telemetry,
                          .commands = uuv::platform().commands,
                          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Io>();
                          }});
  EXPECT_NO_THROW(Engine{registry});
}

}  // namespace
