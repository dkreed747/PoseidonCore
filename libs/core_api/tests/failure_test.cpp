#include "poseidon/core/api/failure.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/triton/values.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

struct Above : Condition {
  In<double> level{this, "level", "", Ref{"example.level"}};
  In<double> limit{this, "limit", "", 0.0};
  In<std::optional<double>> spare{this, "spare", ""};
  bool evaluate(TickContext& ctx) override { return level(ctx) > limit(ctx); }
};
struct Drive : Action {
  Out<double> speed{this, "speed", "", Ref{"example.speed"}};
  Status on_tick(TickContext& ctx) override {
    speed.set(ctx, 2);
    return Status::Running;
  }
  void on_stop(ReadContext& ctx, StopReason /*why*/) override { ctx.fault("stopped driving"); }
};
struct Note : Action {
  Out<std::int64_t> count{this, "count", ""};
  std::int64_t ticks = 0;
  Status on_tick(TickContext& ctx) override {
    if (++ticks % 3 == 0) {
      count.set(ctx, ticks);
    }
    return Status::Running;
  }
};

struct BoardOfEveryTick : Io {
  explicit BoardOfEveryTick(std::vector<Blackboard>& boards) : all{&boards} {}
  void send(const Commands& commands) override {
    all->push_back(dynamic_cast<const Blackboard&>(commands));
  }
  std::vector<Blackboard>* all;
};

NodeDef node(std::string type, std::uint32_t number,
             std::map<std::string, Binding, std::less<>> ports = {},
             std::vector<NodeDef> children = {}) {
  return {.type = std::move(type),
          .ports = std::move(ports),
          .children = std::move(children),
          .id = number};
}

using Known = std::map<std::string, msg::KeyValue>;
void learn(Known& known, const msg::RecordedTick& tick) {
  for (const msg::RecordedChange& change : tick.changes()) {
    if (change.has_value()) {
      known[change.value().key()] = change.value();
    }
  }
}
Known values_of(const msg::RecordedTick& tick) {
  Known known;
  learn(known, tick);
  return known;
}
std::vector<std::string> told_in(const msg::RecordedTick& tick) {
  std::vector<std::string> told;
  for (const msg::RecordedChange& change : tick.changes()) {
    if (change.has_value()) {
      told.push_back(change.value().key());
    } else if (change.has_node()) {
      told.push_back(change.node().node() + ' ' + msg::NodeStatus_Name(change.node().status()));
    } else {
      told.push_back(change.fault().node() + ' ' + change.fault().description());
    }
  }
  return told;
}

struct FailureTest : testing::Test {
  Registry vehicle() {
    Registry made;
    add_composites(made);
    made.add<Above>("Above", "");
    made.add<Drive>("Drive", "");
    made.add<Note>("Note", "");
    made.add(
        IoManifest{.name = "vehicle",
                   .description = "",
                   .telemetry = {shared(telemetry("example.level", Type::Float, "charge", 0.15)),
                                 telemetry("example.never", Type::String, "")},
                   .commands = {command("example.speed", Type::Float, "", 0.5)},
                   .make = [this](Ingest& its, const Settings& /*settings*/) {
                     ingest = &its;
                     return std::make_unique<BoardOfEveryTick>(boards);
                   }});
    return made;
  }
  [[nodiscard]] Tree mission(double limit = 50) const {
    return compile(
               {.name = "patrol",
                .keys = {{"count", Type::Int}},
                .root = node("Sequence", 1, {{"memory", false}},
                             {node("Above", 2),
                              node("Fallback", 3, {{"memory", false}},
                                   {node("Sequence", 4, {{"memory", false}},
                                         {node("Above", 5, {{"limit", limit}}), node("Drive", 6)}),
                                    node("Note", 7, {{"count", Ref{"count"}}})})})},
               registry)
        .value();
  }
  void tick(std::optional<double> level = std::nullopt) {
    if (level) {
      ingest->push("example.level", *level);
    }
    now += 0.1;
    engine.tick(now);
  }
  void fly_and_fail() {
    engine.start(mission());
    for (int count = 0; count < 30; ++count) {
      if (count == 20) {
        ASSERT_TRUE(engine.edit(mission(55)));
      }
      const bool silent = count % 10 == 5;
      tick(silent ? std::nullopt : std::optional{count % 6 < 3 ? 60.0 : 40.0});
    }
    tick(-1);
  }
  [[nodiscard]] msg::GetFailureReply ask(std::size_t last_ticks = 0,
                                         std::size_t room = 1'000'000) const {
    msg::GetFailureReply reply;
    EXPECT_TRUE(api::show(reply,
                          {.record = recorder.last_failure(),
                           .library_id = 4,
                           .revision = 2,
                           .at = Time{std::chrono::seconds{9}}},
                          last_ticks, registry, room));
    msg::GetFailureReply received;
    EXPECT_TRUE(received.ParseFromString(reply.SerializeAsString()));
    return received;
  }
  void expect_the_blackboard_of_each_tick(const msg::GetFailureReply& reply) const {
    Known known;
    std::size_t place = boards.size() - static_cast<std::size_t>(reply.ticks_size());
    for (const msg::RecordedTick& tick : reply.ticks()) {
      learn(known, tick);
      const Blackboard& board = boards.at(place++);
      for (std::size_t index = 0; index < board.size(); ++index) {
        const Slot& slot = board.slot(index);
        const msg::KeyValue& told = known.at(slot.key.name);
        const Stored* held = board.read(index).stored;
        ASSERT_EQ(told.has_value(), held != nullptr)
            << slot.key.name << ' ' << tick.before_failure_ms() << " ms before";
        if (held != nullptr) {
          msg::Value value;
          triton::to_wire(held->value(), slot.key.type, value);
          EXPECT_EQ(told.value().SerializeAsString(), value.SerializeAsString());
        }
      }
    }
  }

  std::vector<Blackboard> boards;
  Ingest* ingest = nullptr;
  Registry registry = vehicle();
  FailureRecorder recorder{registry};
  Engine engine{registry, [this](double time, const std::vector<Event>& events) {
                  recorder.record(time, events);
                }};
  double now = 0;
};

TEST_F(FailureTest, AClientRebuildsTheBlackboardOfEveryTick) {
  fly_and_fail();
  const msg::GetFailureReply reply = ask();
  EXPECT_EQ(reply.mission(), "patrol");
  EXPECT_EQ(reply.library_id(), 4);
  EXPECT_EQ(reply.revision(), 2);
  EXPECT_EQ(reply.failed_at_ns(), 9'000'000'000);
  ASSERT_EQ(reply.ticks_size(), 31);
  EXPECT_EQ(reply.ticks(0).before_failure_ms(), 3000);
  EXPECT_EQ(reply.ticks(30).before_failure_ms(), 0);
  expect_the_blackboard_of_each_tick(reply);
  std::map<std::string, msg::KeyRole> roles;
  for (const msg::KeySpec& key : reply.keys()) {
    roles[key.name()] = key.role();
  }
  EXPECT_EQ(roles, (std::map<std::string, msg::KeyRole>{{"count", msg::KEY_ROLE_MISSION},
                                                        {"example.level", msg::KEY_ROLE_TELEMETRY},
                                                        {"example.never", msg::KEY_ROLE_TELEMETRY},
                                                        {"example.speed", msg::KEY_ROLE_COMMAND}}));
}

TEST_F(FailureTest, TheFirstOfTheLastTicksHasEverything) {
  fly_and_fail();
  const msg::GetFailureReply reply = ask(4);
  ASSERT_EQ(reply.ticks_size(), 4);
  EXPECT_EQ(reply.keys_size(), 4);
  expect_the_blackboard_of_each_tick(reply);
  const msg::RecordedTick& first = reply.ticks(0);
  EXPECT_EQ(values_of(first).size(), 4);
  EXPECT_EQ(first.root().path(), "1");
  EXPECT_TRUE(std::ranges::contains(told_in(first), "3 NODE_STATUS_RUNNING"));
  EXPECT_FALSE(reply.ticks(1).has_root());
  EXPECT_LT(values_of(reply.ticks(1)).size(), 4);
  EXPECT_EQ(ask(1000).ticks_size(), 31);
}

TEST_F(FailureTest, TellsThatAPeersValueIsYoungerThanItSeemed) {
  PeerValue five{
      .source = Id{}, .arrival = 1, .value = std::make_shared<const Stored>(5.0), .written = 0.06};
  engine.set_peers([&five](const PeerKey& /*key*/) { return std::vector{five}; });
  const NodeDef root = node("Sequence", 1, {{"memory", false}},
                            {node("Above", 2, {{"level", Ref{"peer.scout.example.level"}}}),
                             node("Note", 3, {{"count", Ref{"count"}}})});
  engine.start(
      compile({.name = "follow", .keys = {{"count", Type::Int}}, .root = root}, registry).value());
  tick();
  tick();
  five.written = 0.26;
  tick();
  tick();
  tick();
  const msg::GetFailureReply reply = ask();
  ASSERT_EQ(reply.ticks_size(), 5);
  std::map<int, std::uint64_t> told;
  for (int place = 0; place < reply.ticks_size(); ++place) {
    const Known known = values_of(reply.ticks(place));
    if (const auto found = known.find("peer.scout.example.level"); found != known.end()) {
      EXPECT_EQ(found->second.has_value(), place != 4);
      told[place] = found->second.age_ms();
    }
  }
  EXPECT_EQ(told, (std::map<int, std::uint64_t>{{0, 40}, {2, 40}, {4, 240}}));
  const auto role =
      std::ranges::find(reply.keys(), "peer.scout.example.level", &msg::KeySpec::name);
  ASSERT_NE(role, reply.keys().end());
  EXPECT_EQ(role->role(), msg::KEY_ROLE_PEER);
}

TEST_F(FailureTest, RefusesTicksThatDoNotFitAndGivesFewer) {
  fly_and_fail();
  const auto fits = [this](std::size_t last_ticks, std::size_t room) {
    msg::GetFailureReply reply;
    return api::show(reply, {.record = recorder.last_failure(), .at = {}}, last_ticks, registry,
                     room);
  };
  const std::size_t of_two = ask(2).ByteSizeLong();
  EXPECT_TRUE(fits(2, of_two));
  EXPECT_FALSE(fits(0, of_two));
  EXPECT_FALSE(fits(2, of_two / 2));
}

TEST_F(FailureTest, TellsThatAValueGotTooOldAndThatACommandEnded) {
  engine.start(mission());
  tick(60);
  tick();
  tick();
  const msg::GetFailureReply reply = ask();
  ASSERT_EQ(reply.ticks_size(), 3);
  const auto told = [&reply](int tick) { return values_of(reply.ticks(tick)); };
  EXPECT_FALSE(told(1).contains("example.level"));
  EXPECT_FALSE(told(2).at("example.level").has_value());
  EXPECT_EQ(told(2).at("example.level").age_ms(), 200);
  EXPECT_TRUE(told(1).at("example.speed").has_value());
  EXPECT_FALSE(told(2).at("example.speed").has_value());
  EXPECT_FALSE(told(2).at("example.speed").has_age_ms());
  EXPECT_FALSE(told(0).at("example.never").has_age_ms());
}

TEST_F(FailureTest, TellsWhatEachNodeIsBoundToAndAgainAfterAnEdit) {
  fly_and_fail();
  const msg::GetFailureReply reply = ask();
  const auto ports = [](const msg::NodeDefinition& node) {
    std::map<std::string, std::string> bound;
    for (const msg::PortBinding& port : node.ports()) {
      bound[port.port()] =
          port.has_key() ? "$" + port.key() : std::to_string(port.literal().float_value());
    }
    return bound;
  };
  const auto high = [](const msg::RecordedTick& tick) {
    return tick.root().children(1).children(0).children(0);
  };
  EXPECT_EQ(high(reply.ticks(0)).path(), "5");
  EXPECT_EQ(ports(high(reply.ticks(0))), (std::map<std::string, std::string>{
                                             {"level", "$example.level"}, {"limit", "50.000000"}}));
  EXPECT_EQ(ports(high(reply.ticks(20))).at("limit"), "55.000000");
  int trees = 0;
  for (const msg::RecordedTick& tick : reply.ticks()) {
    trees += tick.has_root() ? 1 : 0;
  }
  EXPECT_EQ(trees, 2);
}

TEST_F(FailureTest, TellsWhichNodesChangedWhichWereReachedAndWhatWentWrong) {
  engine.start(mission());
  tick(60);
  tick(60);
  tick(40);
  tick(-1);
  const msg::GetFailureReply reply = ask();
  ASSERT_EQ(reply.ticks_size(), 4);
  EXPECT_EQ(reply.ticks(0).visited(), std::string{0b0111111});
  EXPECT_FALSE(reply.ticks(1).has_visited());
  EXPECT_EQ(reply.ticks(2).visited(), std::string{0b1011111});
  EXPECT_EQ(reply.ticks(3).visited(), std::string{0b0000011});
  const std::string runs = " NODE_STATUS_RUNNING";
  const std::string good = " NODE_STATUS_SUCCESS";
  const std::string bad = " NODE_STATUS_FAILURE";
  const std::string off = " NODE_STATUS_IDLE";
  EXPECT_EQ(told_in(reply.ticks(0)),
            (std::vector<std::string>{"count", "example.level", "example.never", "example.speed",
                                      "2" + good, "5" + good, "example.speed", "6" + runs,
                                      "4" + runs, "3" + runs, "1" + runs}));
  EXPECT_EQ(told_in(reply.ticks(1)), (std::vector<std::string>{"example.level", "example.speed"}));
  const std::vector<std::string> turn{"5" + bad,       "6 stopped driving", "6" + off,
                                      "example.speed", "4" + bad,           "7" + runs};
  std::vector<std::string> third{"example.level"};
  third.append_range(turn);
  EXPECT_EQ(told_in(reply.ticks(2)), third);
  EXPECT_EQ(told_in(reply.ticks(3)), (std::vector<std::string>{"example.level", "2" + bad,
                                                               "7" + off, "3" + off, "1" + bad}));
  std::vector<std::string> as_the_first{"count",         "example.level", "example.never",
                                        "example.speed", "1" + runs,      "2" + good,
                                        "3" + runs};
  as_the_first.append_range(turn);
  EXPECT_EQ(told_in(ask(2).ticks(0)), as_the_first);
}

TEST_F(FailureTest, TellsWhatANodeReadBeforeALaterOneWroteTheKey) {
  engine.start(
      compile(
          {.name = "over",
           .keys = {},
           .root = node("Sequence", 1, {{"memory", false}},
                        {node("Fallback", 2, {{"memory", false}},
                              {node("Above", 3, {{"level", Ref{"example.speed"}}, {"limit", 1.0}}),
                               node("Drive", 4)}),
                         node("Above", 5)})},
          registry)
          .value());
  tick(1);
  tick(-1);
  const msg::GetFailureReply reply = ask();
  EXPECT_EQ(
      told_in(reply.ticks(1)),
      (std::vector<std::string>{"example.level", "3 NODE_STATUS_SUCCESS", "4 stopped driving",
                                "4 NODE_STATUS_IDLE", "example.speed", "2 NODE_STATUS_SUCCESS",
                                "5 NODE_STATUS_FAILURE", "1 NODE_STATUS_FAILURE"}));
}

TEST_F(FailureTest, TellsWhatWasReachedAgainAfterAnEdit) {
  engine.start(mission());
  tick(60);
  ASSERT_TRUE(engine.edit(mission(55)));
  tick(60);
  tick(-1);
  EXPECT_TRUE(ask().ticks(1).has_visited());
}
}  // namespace
