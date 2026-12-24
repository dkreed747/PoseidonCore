#include "poseidon/core/engine/failure_recorder.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {
using namespace poseidon;

struct Above : Condition {
  In<double> level{this, "level", "", Ref{"example.level"}};
  In<double> limit{this, "limit", ""};
  bool evaluate(TickContext& ctx) override { return level(ctx) > limit(ctx); }
};
struct Drive : Action {
  In<double> level{this, "level", "", Ref{"example.level"}};
  Out<double> speed{this, "speed", "", Ref{"example.speed"}};
  Status on_tick(TickContext& ctx) override {
    speed.set(ctx, level(ctx) / 10);
    return Status::Running;
  }
};
struct CountEveryThirdTick : Action {
  Out<std::int64_t> count{this, "count", ""};
  std::int64_t ticks = 0;
  Status on_tick(TickContext& ctx) override {
    if (++ticks % 3 == 0) {
      count.set(ctx, ticks);
    }
    return Status::Running;
  }
};
using Heard = std::vector<std::optional<double>>;
struct Listen : Action {
  In<std::optional<double>> peer{this, "peer", "", Ref{"peer.scout.example.level"}};
  Heard* heard = nullptr;
  Status on_tick(TickContext& ctx) override {
    heard->push_back(peer(ctx));
    return Status::Success;
  }
};
struct End : Action {
  In<bool> well{this, "well", ""};
  Status on_tick(TickContext& ctx) override {
    return well(ctx) ? Status::Success : Status::Failure;
  }
};

struct BoardOfEveryTick : Io {
  explicit BoardOfEveryTick(std::vector<Blackboard>& boards) : all{&boards} {}
  void send(const Commands& commands) override {
    all->push_back(dynamic_cast<const Blackboard&>(commands));
  }
  std::vector<Blackboard>* all;
};

NodeDef node(std::string type, std::map<std::string, Binding, std::less<>> ports = {},
             std::vector<NodeDef> children = {}) {
  return {.type = std::move(type), .ports = std::move(ports), .children = std::move(children)};
}
NodeDef above(double limit) { return node("Above", {{"limit", limit}}); }

struct FailureRecorderTest : testing::Test {
  Registry vehicle() {
    Registry made;
    add_composites(made);
    made.add<Above>("Above", "");
    made.add<Drive>("Drive", "");
    made.add<CountEveryThirdTick>("CountEveryThirdTick", "");
    made.add<End>("End", "");
    NodeManifest listen = manifest<Listen>("Listen", "");
    listen.make = [this] {
      auto made = std::make_unique<Listen>();
      made->heard = &heard;
      return made;
    };
    made.add(std::move(listen));
    made.add(IoManifest{.name = "vehicle",
                        .description = "",
                        .telemetry = {shared(telemetry("example.level", Type::Float, "", 1), 0.25),
                                      telemetry("example.label", Type::String, "")},
                        .commands = {command("example.speed", Type::Float, "", 0.5)},
                        .make = [this](Ingest& its, const Settings& /*settings*/) {
                          ingest = &its;
                          return std::make_unique<BoardOfEveryTick>(boards);
                        }});
    return made;
  }
  [[nodiscard]] Tree compiled(NodeDef root) const {
    return compile({.name = "test", .keys = {{"count", Type::Int}}, .root = std::move(root)},
                   registry)
        .value();
  }
  [[nodiscard]] static NodeDef drive_while_high_and_count_while_low() {
    return node("Sequence", {{"memory", false}},
                {above(0), node("Listen"),
                 node("Fallback", {{"memory", false}},
                      {node("Sequence", {{"memory", false}}, {above(50), node("Drive")}),
                       node("CountEveryThirdTick", {{"count", Ref{"count"}}})})});
  }
  [[nodiscard]] static NodeDef drive_after(std::vector<NodeDef> checks) {
    checks.push_back(node("Drive"));
    return node("Sequence", {{"memory", false}}, std::move(checks));
  }
  void tick(std::optional<double> level = std::nullopt) {
    if (level) {
      ingest->push("example.level", *level);
    }
    now += 0.1;
    engine.tick(now);
  }
  [[nodiscard]] std::shared_ptr<const FailureRecord> failure() const {
    return recorder.last_failure();
  }

  std::vector<Blackboard> boards;
  Heard heard;
  Ingest* ingest = nullptr;
  Registry registry = vehicle();
  FailureRecorder recorder{registry, 1'000'000};
  Engine engine{registry, [this](double time, const std::vector<Event>& events) {
                  recorder.record(time, events);
                }};
  double now = 0;
};

std::optional<Value> value_of(const Slot& slot, double now) {
  const Stored* stored = slot.read(now).stored;
  return stored == nullptr ? std::nullopt : std::optional{stored->value()};
}

void expect_same(const Replay& replay, const Blackboard& board, double now) {
  for (std::size_t index = 0; index < board.size(); ++index) {
    const Slot& slot = board.slot(index);
    const Slot& replayed = replay.keys().at(slot.key.name);
    EXPECT_EQ(value_of(replayed, now), value_of(slot, now)) << slot.key.name << " at " << now;
    EXPECT_EQ(replayed.read(now).age, slot.read(now).age) << slot.key.name << " at " << now;
  }
}

void expect_peer(const Replay& replay, double now, const std::optional<double>& heard) {
  const std::optional<Value> value = value_of(replay.keys().at("peer.scout.example.level"), now);
  EXPECT_EQ(value, heard.transform([](double level) { return Value{level}; })) << "at " << now;
}

TEST_F(FailureRecorderTest, RebuildsWhatEveryKeptTickCouldRead) {
  std::uint64_t arrivals = 0;
  PeerValue last;
  engine.set_peers([this, &arrivals, &last](const PeerKey& /*key*/) {
    const auto part = static_cast<int>(now * 10) % 40;
    if (part % 5 == 0) {
      last = {.source = Id{},
              .arrival = ++arrivals,
              .value = std::make_shared<const Stored>(static_cast<double>(arrivals)),
              .written = now - 0.1};
    }
    return part < 26 ? std::vector{last} : std::vector<PeerValue>{};
  });
  ingest->push("example.label", Value{"written once, long before the failure"});
  tick(60);
  engine.start(compiled(drive_while_high_and_count_while_low()));
  for (int count = 0; count < 1000; ++count) {
    if (count == 700) {
      NodeDef longer = drive_while_high_and_count_while_low();
      longer.children.push_back(above(10));
      ASSERT_TRUE(engine.edit(compiled(std::move(longer))));
    }
    const bool silent = count % 50 == 20;
    tick(silent ? std::nullopt : std::optional{count % 20 < 13 ? 60.0 : 40.0});
  }
  tick(-1);
  ASSERT_FALSE(engine.active());

  ASSERT_TRUE(failure());
  ASSERT_EQ(failure()->ticks.size(), FailureRecorder::kMostTicks);
  Replay replay = failure()->before_first_tick;
  std::size_t place = boards.size() - FailureRecorder::kMostTicks;
  const std::size_t ticks_without_the_mission = 1;
  int reads_of_a_peer = 0;
  for (const FailureRecord::Tick& kept : failure()->ticks) {
    replay.apply(kept.events);
    expect_same(replay, boards.at(place), kept.now);
    if (const std::size_t read = place - ticks_without_the_mission; read < heard.size()) {
      expect_peer(replay, kept.now, heard.at(read));
      reads_of_a_peer += heard.at(read) ? 1 : 0;
      EXPECT_EQ(replay.status_by_node().at(3), Status::Running) << "at " << kept.now;
    }
    ++place;
  }
  EXPECT_EQ(place, boards.size());
  EXPECT_GT(reads_of_a_peer, 100);
  EXPECT_EQ(replay.status_by_node().front(), Status::Failure);
  EXPECT_EQ(replay.status_by_node().size(), replay.tree()->nodes.size());
}

TEST_F(FailureRecorderTest, EndsWithTheFailureAndHoldsItWhileTheFallbackTreeFlies) {
  engine.set_fallback(compiled(node("CountEveryThirdTick")));
  engine.start(compiled(drive_while_high_and_count_while_low()));
  tick(60);
  tick(-1);
  const double failed = now;
  ASSERT_TRUE(failure());
  const auto first = failure();
  for (std::size_t count = 0; count < 2 * FailureRecorder::kMostTicks; ++count) {
    tick(60);
  }
  EXPECT_TRUE(engine.active());
  EXPECT_EQ(failure(), first);
  engine.stop();

  ASSERT_EQ(first->ticks.size(), 2);
  EXPECT_EQ(first->ticks.back().now, failed);
  Replay replay = first->before_first_tick;
  for (const FailureRecord::Tick& kept : first->ticks) {
    replay.apply(kept.events);
  }
  EXPECT_EQ(value_of(replay.keys().at("example.level"), failed), Value{-1.0});
  EXPECT_EQ(replay.tree()->nodes.size(), 8);
  EXPECT_EQ(replay.status_by_node().at(1), Status::Failure);
}

TEST_F(FailureRecorderTest, KeepsAFailureUntilTheNextOneWhateverEndsBetweenThem) {
  engine.set_fallback(
      compiled(node("Sequence", {{"memory", false}}, {above(50), node("CountEveryThirdTick")})));
  engine.start(compiled(node("End", {{"well", false}})));
  tick(60);
  const auto first = failure();
  ASSERT_TRUE(first);
  EXPECT_TRUE(engine.active());
  tick(40);
  EXPECT_FALSE(engine.active());
  EXPECT_EQ(failure(), first);
  engine.start(compiled(node("End", {{"well", true}})));
  tick();
  engine.start(compiled(drive_while_high_and_count_while_low()));
  tick(60);
  engine.stop();
  tick();
  EXPECT_EQ(failure(), first);
  engine.start(compiled(drive_while_high_and_count_while_low()));
  tick(60);
  tick(60);
  tick(-1);
  EXPECT_NE(failure(), first);
  EXPECT_EQ(failure()->ticks.size(), 3);
}

TEST_F(FailureRecorderTest, ReplaysAPeersValueThatComesBackAndOneHeardAgainByAQuickerWay) {
  PeerValue five{
      .source = Id{}, .arrival = 1, .value = std::make_shared<const Stored>(5.0), .written = 0};
  bool in_reach = true;
  engine.set_peers([&five, &in_reach](const PeerKey& /*key*/) {
    return in_reach ? std::vector{five} : std::vector<PeerValue>{};
  });
  engine.start(compiled(drive_while_high_and_count_while_low()));
  tick(60);
  in_reach = false;
  tick(60);
  in_reach = true;
  tick(60);
  five.written = 0.2;
  tick(60);
  tick(60);
  engine.set_time_limit(0.1);
  tick(60);
  EXPECT_EQ(heard, (Heard{5, std::nullopt, std::nullopt, 5, std::nullopt}));
  ASSERT_TRUE(failure());
  Replay replay = failure()->before_first_tick;
  for (std::size_t place = 0; place < heard.size(); ++place) {
    const FailureRecord::Tick& kept = failure()->ticks.at(place);
    replay.apply(kept.events);
    expect_peer(replay, kept.now, heard.at(place));
  }
}

TEST_F(FailureRecorderTest, ForgetsAPeersValueWithTheEditThatDropsIt) {
  bool in_reach = true;
  engine.set_peers([&in_reach](const PeerKey& /*key*/) {
    std::vector<PeerValue> robots;
    if (in_reach) {
      robots.push_back(
          {.source = Id{}, .arrival = 1, .value = std::make_shared<const Stored>(5.0)});
    }
    return robots;
  });
  const auto mission = [](NodeDef last) {
    return node("Sequence", {{"memory", false}}, {above(0), node("Drive"), std::move(last)});
  };
  engine.start(compiled(mission(node("Listen"))));
  tick(60);
  ASSERT_TRUE(engine.edit(compiled(mission(above(1)))));
  tick(60);
  in_reach = false;
  ASSERT_TRUE(engine.edit(compiled(mission(node("Listen")))));
  tick(-1);
  ASSERT_TRUE(failure());
  Replay replay = failure()->before_first_tick;
  std::vector<bool> has_peer;
  for (const FailureRecord::Tick& kept : failure()->ticks) {
    replay.apply(kept.events);
    const auto peer = replay.keys().find("peer.scout.example.level");
    has_peer.push_back(peer != replay.keys().end() && value_of(peer->second, kept.now).has_value());
  }
  EXPECT_EQ(has_peer, (std::vector<bool>{true, false, false}));
}

TEST_F(FailureRecorderTest, KeepsFewerTicksWhereValuesAreLarge) {
  engine.start(compiled(drive_while_high_and_count_while_low()));
  const std::size_t large = 100'000;
  for (int count = 0; count < 50; ++count) {
    ingest->push("example.label", Value{std::string(large, static_cast<char>('a' + (count % 26)))});
    tick(60);
  }
  tick(-1);
  ASSERT_TRUE(failure());
  EXPECT_GE(failure()->ticks.size(), 9);
  EXPECT_LE(failure()->ticks.size(), 11);
  Replay replay = failure()->before_first_tick;
  std::size_t place = boards.size() - failure()->ticks.size();
  for (const FailureRecord::Tick& kept : failure()->ticks) {
    replay.apply(kept.events);
    expect_same(replay, boards.at(place++), kept.now);
  }
}

TEST_F(FailureRecorderTest, KeepsFewerTicksWhereEditsBringLargeTreesAndTheirKeysOnce) {
  const auto mission = [this](double limit) {
    return compiled(drive_after(std::vector(500, above(limit))));
  };
  engine.start(mission(0));
  tick(60);
  for (int count = 0; count < 50; ++count) {
    ASSERT_TRUE(engine.edit(mission(count % 2)));
    tick(60);
  }
  tick(-1);
  ASSERT_TRUE(failure());
  EXPECT_GE(failure()->ticks.size(), 3);
  EXPECT_LE(failure()->ticks.size(), 20);
  Replay replay = failure()->before_first_tick;
  const std::shared_ptr<const Tree::Keys> keys = replay.tree()->keys;
  for (const FailureRecord::Tick& kept : failure()->ticks) {
    replay.apply(kept.events);
    EXPECT_EQ(replay.tree()->keys, keys);
  }
}

TEST_F(FailureRecorderTest, ForgetsAStartWhoseTreeIsOverTheLimitWithTheNextTick) {
  engine.start(compiled(drive_after(std::vector(9000, above(0)))));
  tick(60);
  tick(-1);
  ASSERT_TRUE(failure());
  ASSERT_EQ(failure()->ticks.size(), 1);
  EXPECT_EQ(failure()->before_first_tick.tree()->nodes.size(), 9002);
}

TEST_F(FailureRecorderTest, CountsTheArgumentsOfTheStart) {
  Tree tree = compiled(drive_after({above(0)}));
  tree.arguments = {{"note", Value{std::string(2'000'000, 'x')}}};
  engine.start(std::move(tree));
  tick(60);
  tick(60);
  tick(-1);
  ASSERT_TRUE(failure());
  EXPECT_LT(failure()->ticks.size(), 3);
}

TEST_F(FailureRecorderTest, KeepsTheTickOfTheFailureHoweverLargeItIs) {
  engine.start(compiled(drive_while_high_and_count_while_low()));
  tick(60);
  ingest->push("example.label", Value{std::string(2'000'000, 'x')});
  tick(-1);
  ASSERT_TRUE(failure());
  EXPECT_EQ(failure()->ticks.size(), 1);
}
}  // namespace
