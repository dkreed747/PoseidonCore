#include "poseidon/core/api/flight.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

struct Leg : Action {
  Leg() {
    if (broken) {
      throw std::runtime_error{"no leg"};
    }
  }
  Out<std::int64_t> flown{this, "flown", "1 after a tick."};
  Out<std::string> said{this, "said", "The text of its fault."};
  Status on_tick(TickContext& ctx) override {
    flown.set(ctx, 1);
    said.set(ctx, what);
    if (faulty) {
      ctx.fault(what);
    }
    return next == Status::Failure ? std::exchange(next, Status::Running) : next;
  }
  // NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
  static inline Status next = Status::Running;
  static inline bool faulty = false;
  static inline std::string what = "leg";
  static inline bool broken = false;
  // NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
};

Registry nodes() {
  Registry registry;
  add_composites(registry);
  registry.add<Leg>("Leg", "Runs until told to end.");
  return registry;
}
Tree route(const Registry& registry, const std::vector<std::uint32_t>& legs,
           const std::string& role = "") {
  TreeDef def;
  def.name = "route";
  def.role = role;
  def.root.type = "Sequence";
  def.root.id = 1;
  for (const std::uint32_t leg : legs) {
    def.root.children.push_back({.type = "Leg", .ports = {}, .children = {}, .id = leg});
  }
  return compile(def, registry).value();
}

using Statuses = std::map<std::string, msg::NodeStatus>;
constexpr auto kRunning = msg::NODE_STATUS_RUNNING;
constexpr auto kSuccess = msg::NODE_STATUS_SUCCESS;

struct FlightTest : testing::Test {
  FlightTest() {
    Leg::next = Status::Running;
    Leg::faulty = false;
    Leg::what = "leg";
    engine.set_fallback(route(registry, {7}));
  }
  api::Taken start(std::uint32_t library_id) {
    return flight.apply(
        engine,
        api::Start{
            .library_id = library_id, .revision = 1, .tree = route(registry, {2, 3}, "scout")},
        "client");
  }
  api::Taken edit(std::uint32_t library_id, const std::vector<std::uint32_t>& legs) {
    return flight.apply(
        engine,
        api::Edit{.library_id = library_id, .revision = 2, .tree = route(registry, legs, "relay")},
        "client");
  }
  msg::ChangeEventBatch tick(Status next = Status::Running) {
    Leg::next = next;
    engine.tick(++now);
    return flight.record(std::exchange(happened, {}));
  }
  [[nodiscard]] Statuses told() const {
    msg::GetMissionStateReply reply;
    flight.show(reply);
    Statuses statuses;
    for (const msg::NodeStatusChanged& node : reply.nodes()) {
      statuses[node.node()] = node.status();
    }
    return statuses;
  }

  Registry registry = nodes();
  std::vector<Event> happened;
  Engine engine{registry,
                [this](double /*now*/, const std::vector<Event>& events) { happened = events; }};
  [[nodiscard]] std::string role() const {
    msg::GetMissionStateReply reply;
    flight.show(reply);
    return reply.role();
  }

  api::Flight flight{7, route(registry, {7})};
  double now = 0;
};

TEST_F(FlightTest, RefusesASecondStartWithOtherArguments) {
  const auto start = [this](double speed) {
    msg::PortValue argument;
    argument.set_port("speed");
    argument.mutable_value()->set_float_value(speed);
    return flight.apply(
        engine,
        api::Start{
            .library_id = 5, .revision = 1, .tree = route(registry, {2}), .arguments = {argument}},
        "client");
  };
  EXPECT_EQ(start(2).effect, msg::OUTCOME_APPLIED);
  tick();
  const api::Taken same = start(2);
  EXPECT_EQ(same.code, msg::RESULT_CODE_OK);
  EXPECT_EQ(same.effect, msg::OUTCOME_NO_EFFECT);
  const api::Taken other = start(3);
  EXPECT_EQ(other.code, msg::RESULT_CODE_BUSY);
  EXPECT_EQ(other.running, 5);
  msg::GetMissionStateReply now;
  flight.show(now);
  ASSERT_EQ(now.arguments_size(), 1);
  EXPECT_EQ(now.arguments(0).value().float_value(), 2);

  engine.stop();
  EXPECT_EQ(start(3).effect, msg::OUTCOME_APPLIED);
  flight.show(now);
  EXPECT_EQ(now.arguments(now.arguments_size() - 1).value().float_value(), 3);
}

TEST_F(FlightTest, TellsALateClientEachNodesLastStatus) {
  EXPECT_EQ(told(), Statuses{});
  EXPECT_EQ(start(5).effect, msg::OUTCOME_APPLIED);
  const auto first = tick();
  EXPECT_EQ(first.first_sequence(), 1);
  EXPECT_EQ(flight.summary().latest_sequence(), first.events_size());
  EXPECT_EQ(told(), (Statuses{{"1", kRunning}, {"2", kRunning}}));
  EXPECT_EQ(tick().events_size(), 0);
  EXPECT_EQ(told(), (Statuses{{"1", kRunning}, {"2", kRunning}}));

  EXPECT_EQ(edit(5, {3, 4}).effect, msg::OUTCOME_APPLIED);
  tick();
  EXPECT_EQ(told(), (Statuses{{"1", kRunning}, {"3", kRunning}}));
  tick(Status::Success);
  EXPECT_EQ(told(), (Statuses{{"1", kSuccess}, {"3", kSuccess}, {"4", kSuccess}}));
  EXPECT_EQ(flight.summary().state(), msg::MISSION_STATE_SUCCEEDED);

  EXPECT_EQ(start(5).effect, msg::OUTCOME_APPLIED);
  tick();
  EXPECT_EQ(told(), (Statuses{{"1", kRunning}, {"2", kRunning}}));
}

TEST_F(FlightTest, TellsOfTheFallbackTreeOnceItHasTakenOver) {
  start(5);
  tick();
  tick(Status::Failure);
  EXPECT_TRUE(flight.summary().fallback_active());
  EXPECT_EQ(told(), (Statuses{{"1", kRunning}, {"7", kRunning}}));
  tick(Status::Success);
  EXPECT_FALSE(flight.summary().fallback_active());
  EXPECT_EQ(told(), (Statuses{{"1", kSuccess}, {"7", kSuccess}}));
  msg::GetMissionStateReply reply;
  flight.show(reply);
  EXPECT_TRUE(reply.nodes_of_fallback());
}

TEST_F(FlightTest, SaysWhatARestartInterruptedUntilAMissionStarts) {
  const auto note = [this] {
    msg::GetMissionStateReply reply;
    flight.show(reply);
    EXPECT_TRUE(msg::GetMissionStateReply{}.ParseFromString(reply.SerializeAsString()));
    return reply.restart_note();
  };
  EXPECT_EQ(note(), "");
  flight.set_restart_note("'route': \xff");
  EXPECT_EQ(note(), "'route': ?");
  engine.fault("the tick overran");
  tick();
  EXPECT_EQ(flight.summary().fault_count(), 1);
  EXPECT_EQ(note(), "'route': ?");
  start(5);
  tick();
  EXPECT_EQ(note(), "");
}

TEST_F(FlightTest, GoesOnAfterARestartAndStillSaysSo) {
  start(5);
  tick();
  const Progress left = engine.progress();
  engine.stop();
  tick();
  flight.set_restart_note("it goes on");
  EXPECT_TRUE(flight.resume(
      engine, {.library_id = 5, .revision = 1, .tree = route(registry, {2, 3})}, left, 1));
  const auto batch = tick();
  EXPECT_EQ(batch.events(0).mission().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(batch.events(0).mission().cause(), msg::MISSION_CAUSE_RESTART);
  EXPECT_EQ(batch.events(0).mission().library_id(), 5);
  msg::GetMissionStateReply reply;
  flight.show(reply);
  EXPECT_EQ(reply.restart_note(), "it goes on");
}

TEST_F(FlightTest, TellsTheRoleOfTheTreeThatFlies) {
  EXPECT_EQ(role(), "");
  start(5);
  tick();
  EXPECT_EQ(role(), "scout");
  edit(5, {2, 3});
  tick();
  EXPECT_EQ(role(), "relay");
  tick(Status::Failure);
  EXPECT_TRUE(flight.summary().fallback_active());
  EXPECT_EQ(role(), "");
  tick(Status::Success);
  EXPECT_EQ(role(), "");
  start(5);
  tick();
  tick(Status::Success);
  EXPECT_EQ(role(), "");
}

TEST_F(FlightTest, StartsOneMissionAndTakesAnEditOnlyForTheOneThatFlies) {
  EXPECT_EQ(edit(5, {2}).effect, msg::OUTCOME_NO_EFFECT);
  EXPECT_FALSE(flight.changed());
  EXPECT_EQ(start(5).effect, msg::OUTCOME_APPLIED);
  EXPECT_TRUE(flight.changed());
  tick();
  EXPECT_FALSE(flight.changed());
  EXPECT_EQ(start(5).code, msg::RESULT_CODE_OK);
  EXPECT_FALSE(flight.changed());
  const api::Taken refused = start(6);
  EXPECT_EQ(refused.code, msg::RESULT_CODE_BUSY);
  EXPECT_EQ(refused.running, 5);
  EXPECT_EQ(edit(6, {2}).effect, msg::OUTCOME_NO_EFFECT);
  tick(Status::Success);
  const api::Taken late = edit(5, {2});
  EXPECT_EQ(late.code, msg::RESULT_CODE_OK);
  EXPECT_EQ(late.effect, msg::OUTCOME_NO_EFFECT);
}

TEST_F(FlightTest, NamesTheNodesAsTheEditedTreeHasThem) {
  start(5);
  tick();
  EXPECT_EQ(flight.summary().active_node(), "2");
  EXPECT_EQ(edit(5, {4, 2, 3}).effect, msg::OUTCOME_APPLIED);
  EXPECT_TRUE(flight.changed());
  Leg::faulty = true;
  std::string faulty;
  const auto batch = tick();
  for (const msg::ChangeEvent& event : batch.events()) {
    faulty = event.has_fault() ? event.fault().node() : faulty;
  }
  EXPECT_EQ(faulty, "4");
  EXPECT_EQ(flight.summary().active_node(), "4");
}

TEST_F(FlightTest, AFaultLeavesItsEventsReadableWhateverItSays) {
  start(5);
  Leg::faulty = true;
  for (const auto& [what, shown] : std::map<std::string, std::string>{
           {"auv1 is Zo\u00eb", "auv1 is Zo\u00eb"}, {"auv1 is Zo\xeb", "auv1 is Zo?"}}) {
    Leg::what = what;
    msg::ChangeEventBatch read;
    EXPECT_TRUE(read.ParseFromString(tick().SerializeAsString()));
    EXPECT_TRUE(std::ranges::any_of(read.events(), [&shown](const msg::ChangeEvent& event) {
      return event.has_fault() && event.fault().description() == shown;
    })) << shown;
  }
}

TEST_F(FlightTest, TellsOfASubtreeAsANodeAndNamesThePathToAFaultInIt) {
  TreeDef def;
  def.name = "route";
  def.root = {.type = "Hop",
              .ports = {},
              .children = {{.type = "Leg", .ports = {}, .children = {}, .id = 1}},
              .id = 8,
              .subtree = true};
  Leg::faulty = true;
  flight.apply(engine,
               api::Start{.library_id = 5, .revision = 1, .tree = compile(def, registry).value()},
               "client");
  const auto batch = tick();
  EXPECT_EQ(told(), (Statuses{{"8", kRunning}, {"8/1", kRunning}}));
  EXPECT_EQ(flight.summary().active_node(), "8/1");
  EXPECT_TRUE(std::ranges::any_of(batch.events(), [](const msg::ChangeEvent& event) {
    return event.has_fault() && event.fault().node() == "8/1";
  }));
}

TEST_F(FlightTest, NamesNoNodeThatAnEditTookAway) {
  start(5);
  tick();
  EXPECT_EQ(flight.summary().active_node(), "2");
  edit(5, {3});
  tick(Status::Success);
  EXPECT_EQ(flight.summary().active_node(), "");
}

TEST_F(FlightTest, StaysAsItWasWhenAMissionCannotBeMade) {
  start(5);
  tick();
  tick(Status::Success);
  Tree tree = route(registry, {2});
  Leg::broken = true;
  const api::Taken refused = flight.apply(
      engine, api::Start{.library_id = 6, .revision = 1, .tree = std::move(tree)}, "client");
  Leg::broken = false;
  EXPECT_EQ(refused.code, msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(refused.why, "node type 'Leg' cannot be made: no leg\n");
  EXPECT_EQ(flight.summary().library_id(), 5);
  EXPECT_EQ(flight.summary().state(), msg::MISSION_STATE_SUCCEEDED);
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
  EXPECT_EQ(ended.principal(), "another");
  EXPECT_EQ(flight.apply(engine, api::Stop{}, "another").effect, msg::OUTCOME_NO_EFFECT);
}

TEST_F(FlightTest, TellsOfAFailureThatNoFallbackTreeFollows) {
  engine.set_fallback({});
  start(5);
  const auto batch = tick(Status::Failure);
  EXPECT_EQ(batch.events(batch.events_size() - 1).mission().cause(), msg::MISSION_CAUSE_FAILED);
  EXPECT_EQ(flight.summary().state(), msg::MISSION_STATE_FAILED);
  EXPECT_FALSE(flight.summary().fallback_active());
}

TEST_F(FlightTest, GivesTheOutputsOfAMissionThatSucceeded) {
  const auto told = [this] {
    msg::GetMissionStateReply reply;
    flight.show(reply);
    return reply;
  };
  TreeDef def;
  def.name = "count";
  def.keys = {{"#legs", Type::Int}};
  def.root.type = "Leg";
  def.root.ports = {{"flown", Ref{"#legs"}}};
  def.interface = {out("legs", Type::Int, "", Ref{"#legs"})};
  flight.apply(engine,
               api::Start{.library_id = 5, .revision = 1, .tree = compile(def, registry).value()},
               "client");
  tick();
  EXPECT_EQ(told().outputs_size(), 0);
  const auto batch = tick(Status::Success);
  const msg::MissionChanged& ended = batch.events(batch.events_size() - 1).mission();
  ASSERT_EQ(ended.outputs_size(), 1);
  EXPECT_EQ(ended.outputs(0).port(), "legs");
  EXPECT_EQ(ended.outputs(0).value().int_value(), 1);
  EXPECT_EQ(told().outputs_size(), 1);
  start(5);
  tick();
  EXPECT_EQ(told().outputs_size(), 0);
}

TEST_F(FlightTest, LeavesOutAnOutputThatIsTooLargeAndSaysSo) {
  TreeDef def;
  def.name = "tell";
  def.keys = {{"#legs", Type::Int}, {"#said", Type::String}};
  def.root.type = "Leg";
  def.root.ports = {{"flown", Ref{"#legs"}}, {"said", Ref{"#said"}}};
  def.interface = {out("said", Type::String, "", Ref{"#said"}),
                   out("legs", Type::Int, "", Ref{"#legs"})};
  Leg::what = std::string(70000, 'x');
  flight.apply(engine,
               api::Start{.library_id = 5, .revision = 1, .tree = compile(def, registry).value()},
               "client");
  const auto batch = tick(Status::Success);
  msg::GetMissionStateReply reply;
  flight.show(reply);
  ASSERT_EQ(reply.outputs_size(), 1);
  EXPECT_EQ(reply.outputs(0).port(), "legs");
  EXPECT_TRUE(std::ranges::any_of(batch.events(), [](const msg::ChangeEvent& event) {
    return event.fault().description().starts_with("output 'said' is left out: it takes ");
  }));
}

TEST_F(FlightTest, SaysWhyTheMissionFailed) {
  const auto told = [this] {
    msg::GetMissionStateReply reply;
    flight.show(reply);
    return reply;
  };
  start(5);
  tick();
  EXPECT_FALSE(told().has_error());
  Leg::faulty = true;
  Leg::what = "leg \xEB";
  const auto batch = tick(Status::Failure);
  const auto failed = std::ranges::find_if(batch.events(), [](const msg::ChangeEvent& event) {
    return event.mission().cause() == msg::MISSION_CAUSE_FAILED;
  });
  ASSERT_NE(failed, batch.events().end());
  const msg::MissionError& error = failed->mission().error();
  EXPECT_EQ(error.node(), "2");
  EXPECT_EQ(error.type(), "Leg");
  EXPECT_EQ(error.message(), "leg ?");
  tick(Status::Failure);
  EXPECT_EQ(told().error().SerializeAsString(), error.SerializeAsString());
  start(5);
  tick();
  EXPECT_FALSE(told().has_error());

  engine.stop();
  EXPECT_TRUE(engine.fall_back({.name = "lost", .restarts = 1}, "killed"));
  tick();
  EXPECT_EQ(told().error().message(), "killed");
}

}  // namespace
