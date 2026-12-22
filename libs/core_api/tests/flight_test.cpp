#include "poseidon/core/api/flight.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

// Ends when a test says so, and raises a fault at each tick if a test says so.
struct Leg : Action {
  Status on_tick(TickContext& ctx) override {
    if (faulty) {
      ctx.fault("leg");
    }
    return next;
  }
  // NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
  static inline Status next = Status::Running;
  static inline bool faulty = false;
  // NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
};

Registry nodes() {
  Registry registry;
  add_composites(registry);
  registry.add<Leg>("Leg", "Runs until told to end.");
  return registry;
}
// A Sequence, node 1, of legs with these node IDs.
Tree route(const Registry& registry, const std::vector<std::uint32_t>& legs) {
  TreeDef def;
  def.name = "route";
  def.root.type = "Sequence";
  def.root.id = 1;
  for (const std::uint32_t leg : legs) {
    def.root.children.push_back({.type = "Leg", .ports = {}, .children = {}, .id = leg});
  }
  return compile(def, registry).value();
}

// An engine and a flight, and what they are asked.
struct FlightTest : testing::Test {
  FlightTest() {
    Leg::next = Status::Running;
    Leg::faulty = false;
    engine.set_fallback(route(registry, {2}));
  }
  api::Taken start(std::uint32_t library_id) {
    return flight.apply(
        engine,
        api::Start{.library_id = library_id, .revision = 1, .tree = route(registry, {2, 3})},
        "client");
  }
  api::Taken edit(std::uint32_t library_id, const std::vector<std::uint32_t>& legs) {
    return flight.apply(
        engine, api::Edit{.library_id = library_id, .revision = 2, .tree = route(registry, legs)},
        "client");
  }
  msg::ChangeEventBatch tick(Status next = Status::Running) {
    Leg::next = next;
    engine.tick(++now);
    return flight.record(std::exchange(happened, {}));
  }
  Registry registry = nodes();
  std::vector<Event> happened;
  Engine engine{registry,
                [this](double /*now*/, const std::vector<Event>& events) { happened = events; }};
  api::Flight flight{7, route(registry, {2})};
  double now = 0;
};

TEST_F(FlightTest, StartsOneMissionAndTakesAnEditOnlyForTheOneThatFlies) {
  EXPECT_EQ(edit(5, {2}).effect, msg::OUTCOME_NO_EFFECT);
  EXPECT_FALSE(flight.changed());
  EXPECT_EQ(start(5).effect, msg::OUTCOME_APPLIED);
  EXPECT_TRUE(flight.changed());
  tick();
  EXPECT_FALSE(flight.changed());
  EXPECT_EQ(start(5).code, msg::RESULT_CODE_OK);
  EXPECT_FALSE(flight.changed());  // it was running
  const api::Taken refused = start(6);
  EXPECT_EQ(refused.code, msg::RESULT_CODE_BUSY);
  EXPECT_EQ(refused.running, 5);
  EXPECT_EQ(edit(6, {2}).effect, msg::OUTCOME_NO_EFFECT);
  tick(Status::Success);
  const api::Taken late = edit(5, {2});  // the mission ended while the edit was on its way
  EXPECT_EQ(late.code, msg::RESULT_CODE_OK);
  EXPECT_EQ(late.effect, msg::OUTCOME_NO_EFFECT);
}

// The edit puts a leg first, so every node behind it moves in the engine's list.
TEST_F(FlightTest, NamesTheNodesAsTheEditedTreeHasThem) {
  start(5);
  tick();
  EXPECT_EQ(flight.summary().active_node(), 2);
  EXPECT_EQ(edit(5, {4, 2, 3}).effect, msg::OUTCOME_APPLIED);
  EXPECT_TRUE(flight.changed());
  Leg::faulty = true;
  std::uint32_t faulty = 0;
  for (const msg::ChangeEvent& event : tick().events()) {
    faulty = event.has_fault() ? event.fault().node() : faulty;
  }
  EXPECT_EQ(faulty, 4);
  EXPECT_EQ(flight.summary().active_node(), 4);
}

TEST_F(FlightTest, NumbersItsEventsAndNamesTheClientThatStopsTheMission) {
  start(5);
  const auto first = tick();
  EXPECT_EQ(first.first_sequence(), 1);
  EXPECT_EQ(flight.apply(engine, api::Stop{}, "another").effect, msg::OUTCOME_APPLIED);
  const auto last = tick();
  ASSERT_GT(last.events_size(), 0);
  EXPECT_EQ(last.first_sequence(), first.events_size() + 1);
  const msg::MissionChanged& ended = last.events(last.events_size() - 1).mission();
  EXPECT_EQ(ended.state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(ended.client_id(), "another");
  EXPECT_EQ(flight.apply(engine, api::Stop{}, "another").effect, msg::OUTCOME_NO_EFFECT);
}

// The phases of the engine as clients are told them. The end of the fallback tree is no event.
TEST_F(FlightTest, TellsHowTheMissionEndsAndWhetherTheFallbackTreeFlies) {
  const auto told = [](const msg::ChangeEventBatch& batch) {
    std::vector<std::pair<msg::MissionState, msg::MissionCause>> found;
    for (const msg::ChangeEvent& event : batch.events()) {
      if (event.has_mission()) {
        found.emplace_back(event.mission().state(), event.mission().cause());
      }
    }
    return found;
  };
  using Told = decltype(told({}));
  start(5);
  EXPECT_EQ(told(tick()), (Told{{msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_COMMAND}}));
  EXPECT_EQ(told(tick(Status::Failure)),
            (Told{{msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FAILED},
                  {msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FALLBACK}}));
  EXPECT_TRUE(flight.summary().fallback_active());
  EXPECT_EQ(told(tick(Status::Success)), Told{});
  EXPECT_FALSE(flight.summary().fallback_active());
  EXPECT_EQ(flight.summary().state(), msg::MISSION_STATE_FAILED);

  engine.set_fallback({});
  start(6);
  EXPECT_EQ(told(tick(Status::Failure)),
            (Told{{msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_COMMAND},
                  {msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FAILED}}));
  start(7);
  tick();
  tick();
  EXPECT_EQ(told(tick(Status::Success)).back(),
            (std::pair{msg::MISSION_STATE_SUCCEEDED, msg::MISSION_CAUSE_COMPLETED}));
}

}  // namespace
