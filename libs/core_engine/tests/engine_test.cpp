#include "poseidon/core/engine/engine.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace survey {
struct Plan {
  std::uint8_t passes = 1;
};
POSEIDON_STRUCT(Plan, "survey.Plan", passes)
struct Route {
  std::vector<double> legs;
};
POSEIDON_STRUCT(Route, "survey.Route", legs)
}  // namespace survey

namespace {
using namespace poseidon;

struct Platform {
  double pos = 0;
  std::optional<double> speed;
  std::optional<double> depth;
  bool silent = false;
  Ingest* ingest = nullptr;
};

class FakeIo : public Io {
 public:
  FakeIo(Ingest& ingest, Platform& platform) : ingest_{&ingest}, platform_{&platform} {
    platform.ingest = &ingest;
    if (!platform_->silent) {
      ingest_->push("example.pos", platform_->pos);
    }
  }
  void send(const Commands& commands) override {
    const Value* speed = commands.get("cmd.speed");
    platform_->speed = speed == nullptr ? std::nullopt : std::optional{std::get<double>(*speed)};
    const Value* depth = commands.get("cmd.depth");
    platform_->depth = depth == nullptr ? std::nullopt : std::optional{std::get<double>(*depth)};
    platform_->pos += platform_->speed.value_or(0) * kPeriod;
    if (!platform_->silent) {
      ingest_->push("example.pos", platform_->pos);
    }
  }
  static constexpr double kPeriod = 0.1;

 private:
  Ingest* ingest_;
  Platform* platform_;
};

std::string_view near_home(const Value& value) {
  return std::abs(std::get<double>(value)) <= 1000 ? "" : "within a kilometre";
}

struct GoTo : Action {
  In<double> target{this, "target", "metres", near_home};
  In<double> pos{this, "pos", "metres", Ref{"example.pos"}, near_home};
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  Out<bool> arrived{this, "arrived", ""};

  Status on_tick(TickContext& ctx) override {
    if (std::abs(target(ctx) - pos(ctx)) < 0.05) {
      arrived.set(ctx, true);
      return Status::Success;
    }
    speed.set(ctx, target(ctx) > pos(ctx) ? 1.0 : -1.0);
    return Status::Running;
  }
  void on_stop(ReadContext& ctx, StopReason why) override {
    ctx.fault("stop " + std::to_string(std::to_underlying(why)));
  }
};
struct IsTrue : Condition {
  In<bool> flag{this, "flag", ""};
  bool evaluate(TickContext& ctx) override { return flag(ctx); }
};
struct Sees : Condition {
  In<std::optional<double>> pos{this, "pos", "metres"};
  bool evaluate(TickContext& ctx) override { return pos(ctx).has_value(); }
};
struct Survey : Condition {
  In<int> lines{this, "lines", ""};
  In<survey::Plan> plan{this, "plan", "", survey::Plan{}};
  bool evaluate(TickContext& ctx) override {
    return std::cmp_greater(lines(ctx), plan(ctx).passes);
  }
};
struct Fixed : Node {
  static constexpr Kind kKind = Kind::Action;
  In<std::string> says{this, "says", ""};
  Status tick(TickContext& ctx) override {
    const std::string said = says(ctx);
    if (said == "throw") {
      throw std::runtime_error("boom");
    }
    if (said == "running") {
      return Status::Running;
    }
    return said == "success" ? Status::Success : Status::Failure;
  }
  void stop(ReadContext& ctx, StopReason /*why*/) override { ctx.fault("fixed stopped"); }
};
struct Frame : Decorator {
  In<bool> throws{this, "throws", "", false};
  Status tick(TickContext& ctx) override {
    ctx.tick_child();
    if (throws(ctx)) {
      throw std::runtime_error("boom");
    }
    return Status::Running;
  }
  void stop(ReadContext& ctx, StopReason /*why*/) override { ctx.fault("frame stopped"); }
};
struct Clock : Action {
  In<bool> runs{this, "runs", ""};
  Status on_tick(TickContext& ctx) override {
    ctx.fault(std::to_string(ctx.now()));
    return runs(ctx) ? Status::Running : Status::Success;
  }
  void on_stop(ReadContext& ctx, StopReason /*why*/) override {
    ctx.fault(std::to_string(ctx.now()));
  }
};
struct Count : Action {
  int ticks = 0;
  Status on_tick(TickContext& ctx) override {
    ctx.fault("tick " + std::to_string(++ticks));
    return Status::Failure;
  }
};
struct Clumsy : Action {
  In<bool> runs{this, "runs", ""};
  In<bool> breaks{this, "breaks", "", false};
  Status on_tick(TickContext& ctx) override {
    if (breaks(ctx)) {
      throw std::runtime_error("the real reason");
    }
    return runs(ctx) ? Status::Running : Status::Success;
  }
  void on_stop(ReadContext& /*ctx*/, StopReason /*why*/) override {
    throw std::runtime_error("dropped it");
  }
};
struct Drive : Action {
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  In<double> commanded{this, "commanded", "m/s", Ref{"cmd.speed"}};
  In<bool> runs{this, "runs", ""};
  Status on_tick(TickContext& ctx) override {
    speed.set(ctx, 3);
    return runs(ctx) ? Status::Running : Status::Success;
  }
  void on_stop(ReadContext& ctx, StopReason /*why*/) override {
    ctx.fault(std::format("stopped at {:.1f}", commanded(ctx)));
  }
};
struct Dive : Action {
  Out<double> depth{this, "depth", "metres", Ref{"cmd.depth"}};
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  In<int> fails_in{this, "fails_in", ""};
  In<bool> throws{this, "throws", "", false};
  int ticks = 0;
  Status on_tick(TickContext& ctx) override {
    depth.set(ctx, 50);
    speed.set(ctx, 2);
    if (++ticks < fails_in(ctx)) {
      return Status::Running;
    }
    if (throws(ctx)) {
      throw std::runtime_error("boom");
    }
    return Status::Failure;
  }
};
struct Nudge : Action {
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  In<double> to{this, "to", "m/s"};
  In<int> first{this, "first", "", 1};
  In<int> every{this, "every", "", 2};
  In<int> ends{this, "ends", "", 0};
  int ticks = 0;
  Status on_tick(TickContext& ctx) override {
    ++ticks;
    if (ticks >= first(ctx) && (ticks - first(ctx)) % every(ctx) == 0) {
      speed.set(ctx, to(ctx));
    }
    return ticks == ends(ctx) ? Status::Success : Status::Running;
  }
};
struct Lead : Decorator {
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  bool led = false;
  Status tick(TickContext& ctx) override {
    if (!std::exchange(led, true)) {
      speed.set(ctx, 1);
    }
    return ctx.tick_child();
  }
};
struct Leash : Decorator {
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  In<double> pos{this, "pos", "metres", Ref{"example.pos"}};
  Status tick(TickContext& ctx) override {
    if (pos(ctx) < 0.15) {
      return ctx.tick_child();
    }
    speed.set(ctx, 0);
    return Status::Running;
  }
};
struct Trail : Decorator {
  Out<double> speed{this, "speed", "m/s", Ref{"cmd.speed"}};
  Status tick(TickContext& ctx) override {
    const Status status = ctx.tick_child();
    speed.set(ctx, 0);
    return status;
  }
};
struct Past : Condition {
  In<double> limit{this, "limit", "metres"};
  In<double> pos{this, "pos", "metres", Ref{"example.pos"}};
  bool evaluate(TickContext& ctx) override { return pos(ctx) > limit(ctx); }
};
struct Lines : Action {
  In<int> lines{this, "lines", ""};
  State<int> line{this, 1};
  Status on_start(TickContext& ctx) override {
    ctx.fault("start");
    return on_tick(ctx);
  }
  Status on_tick(TickContext& ctx) override {
    ctx.fault("line " + std::to_string(*line));
    return ++*line > lines(ctx) ? Status::Success : Status::Running;
  }
};
struct Raise : Condition {
  Out<bool> flag{this, "flag", ""};
  bool evaluate(TickContext& ctx) override {
    flag.set(ctx, true);
    ctx.fault("raised");
    return true;
  }
};
struct Twice : Decorator {
  Status tick(TickContext& ctx) override {
    ctx.tick_child();
    return ctx.tick_child();
  }
};
struct Once : Condition {
  bool asked = false;
  bool evaluate(TickContext& /*ctx*/) override { return !std::exchange(asked, true); }
};
struct Unsaved : Action {
  State<std::uint64_t> big{this, 7};
  Status on_start(TickContext& /*ctx*/) override {
    *big = std::numeric_limits<std::uint64_t>::max();
    return Status::Running;
  }
  Status on_tick(TickContext& /*ctx*/) override {
    return *big == 7 ? Status::Failure : Status::Running;
  }
};

struct Bytes : Action {
  Out<std::string> out{this, "out", ""};
  Out<std::string> copy{this, "copy", ""};
  State<std::vector<std::string>> kept{this, {"none"}};
  Status on_tick(TickContext& ctx) override {
    *kept = {"text", kTexts.at(place++)};
    out.set(ctx, kept->back());
    copy.set(ctx, kept->back());
    return Status::Running;
  }
  static constexpr std::array<const char*, 4> kTexts{"\u00e9", "a\xff", "\xc3", "\xed\xa0\x80"};
  std::size_t place = 0;
};

struct Report : Action {
  In<double> pos{this, "pos", "metres"};
  Status on_tick(TickContext& ctx) override {
    const double value = pos(ctx);
    const auto sample = pos.sample(ctx);
    ctx.fault(std::format("{} from tick {}, {:.2f} s old", value, sample.tick, sample.age));
    return Status::Running;
  }
};
struct ReadsAsItStops : Action {
  In<double> pos{this, "pos", "metres"};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Running; }
  void on_stop(ReadContext& ctx, StopReason /*why*/) override {
    ctx.fault(std::to_string(pos(ctx)));
  }
};

Registry make_registry(Platform& platform) {
  Registry registry;
  add_composites(registry);
  registry.add(
      IoManifest{.name = "fake",
                 .description = "",
                 .telemetry = {telemetry("example.pos", Type::Float, "metres", 0.25),
                               shared(telemetry("example.shared", Type::Float, "", 0.15), 0.25)},
                 .commands = {command("cmd.speed", Type::Float, "m/s", 0.25),
                              command("cmd.depth", Type::Float, "metres", 0.25)},
                 .make = [&platform](Ingest& ingest, const Settings& /*settings*/) {
                   return std::make_unique<FakeIo>(ingest, platform);
                 }});
  registry.add<GoTo>("GoTo", "");
  registry.add<IsTrue>("IsTrue", "");
  registry.add<Fixed>("Fixed", "");
  registry.add<Sees>("Sees", "");
  registry.add<Frame>("Frame", "");
  registry.add<Clock>("Clock", "");
  registry.add<Count>("Count", "");
  registry.add<Clumsy>("Clumsy", "");
  registry.add<Drive>("Drive", "");
  registry.add<Dive>("Dive", "");
  registry.add<Survey>("Survey", "");
  registry.add<Nudge>("Nudge", "");
  registry.add<Lead>("Lead", "");
  registry.add<Leash>("Leash", "");
  registry.add<Trail>("Trail", "");
  registry.add<Past>("Past", "");
  registry.add<Lines>("Lines", "");
  registry.add<Raise>("Raise", "");
  registry.add<Twice>("Twice", "");
  registry.add<Unsaved>("Unsaved", "");
  registry.add<Bytes>("Bytes", "");
  registry.add<Once>("Once", "");
  registry.add<Report>("Report", "");
  registry.add<ReadsAsItStops>("ReadsAsItStops", "");
  return registry;
}

NodeDef node(std::string type, std::map<std::string, Binding, std::less<>> ports = {},
             std::vector<NodeDef> children = {}) {
  return {.type = std::move(type), .ports = std::move(ports), .children = std::move(children)};
}
NodeDef go_to(double target) { return node("GoTo", {{"target", target}}); }
NodeDef fixed(std::string says) { return node("Fixed", {{"says", std::move(says)}}); }
NodeDef nudge(double speed, std::int64_t first, std::int64_t every = 2) {
  return node("Nudge", {{"to", speed}, {"first", first}, {"every", every}});
}
NodeDef lines(std::int64_t count) { return node("Lines", {{"lines", count}}); }
NodeDef named(std::uint32_t name, NodeDef def) {
  def.id = name;
  return def;
}
NodeDef legs(const std::vector<double>& targets, std::string type = "Sequence") {
  NodeDef route = named(1, node(std::move(type)));
  for (const double target : targets) {
    route.children.push_back(
        named(static_cast<std::uint32_t>(route.children.size() + 2), go_to(target)));
  }
  return route;
}

using Visits = std::vector<std::vector<std::size_t>>;

struct EngineTest : testing::Test {
  [[nodiscard]] Tree compiled(NodeDef root,
                              std::map<std::string, Type, std::less<>> keys = {}) const {
    auto tree =
        compile({.name = "test", .keys = std::move(keys), .root = std::move(root)}, registry);
    EXPECT_TRUE(tree.has_value()) << tree.error().front();
    return tree.value_or(Tree{});
  }
  void start(NodeDef root, std::map<std::string, Type, std::less<>> keys = {}) {
    engine.start(compiled(std::move(root), std::move(keys)), true);
  }
  std::optional<Status> run(int limit = 100) {
    std::optional<Status> result = Status::Running;
    for (; limit > 0 && result == Status::Running; --limit) {
      result = tick();
    }
    return result;
  }
  std::optional<Status> tick() { return engine.tick(now += FakeIo::kPeriod); }

  template <class E>
  [[nodiscard]] std::vector<E> seen() const {
    std::vector<E> found;
    for (const Event& event : events) {
      if (const auto* match = std::get_if<E>(&event)) {
        found.push_back(*match);
      }
    }
    return found;
  }
  [[nodiscard]] bool faulted(std::string_view what) const {
    return std::ranges::any_of(seen<Fault>(),
                               [what](const Fault& fault) { return fault.what.contains(what); });
  }

  [[nodiscard]] Visits visits() const {
    Visits found;
    for (const Visited& visited : seen<Visited>()) {
      std::vector<std::size_t>& nodes = found.emplace_back();
      for (std::size_t node = 0; node < visited.by_node.size(); ++node) {
        if (visited.by_node.at(node)) {
          nodes.push_back(node);
        }
      }
    }
    return found;
  }

  [[nodiscard]] std::vector<std::string> faults() const {
    std::vector<std::string> found;
    for (const Fault& fault : seen<Fault>()) {
      found.push_back((fault.node ? std::to_string(*fault.node) : "engine") + " " + fault.what);
    }
    return found;
  }

  Platform platform;
  Registry registry = make_registry(platform);
  std::vector<Event> events;
  double now = 0;
  EventSink keep = [this](double /*now*/, const std::vector<Event>& batch) {
    events.insert(events.end(), batch.begin(), batch.end());
  };
  Engine engine{registry, keep};
};

TEST_F(EngineTest, CompilerReportsEveryMistake) {
  const auto tree = compile(
      {.name = "bad",
       .keys = {{"flag", Type::Bool}, {"count", Type::Int}},
       .root =
           node("Sequence", {{"memory", std::int64_t{1}}, {"nope", true}},
                {node("Sequence"), node("Missing", {}, {node("Leg@59e152")}), node("GoTo"),
                 node("GoTo", {{"target", 1.0}, {"pos", Ref{"gps"}}}),
                 node("GoTo", {{"target", 1.0}, {"speed", Ref{"example.pos"}}}),
                 node("GoTo", {{"target", 1.0}, {"speed", 2.0}}),
                 node("GoTo", {{"target", Ref{"count"}}}), node("IsTrue", {{"flag", Ref{"flag"}}}),
                 node("Fixed", {{"says", "running"}}, {fixed("success")})})},
      registry);
  ASSERT_FALSE(tree.has_value());
  const std::string errors = testing::PrintToString(tree.error());
  EXPECT_EQ(tree.error().size(), 12) << errors;
  for (const char* expected :
       {"node 3 (Missing): unknown node type", "node 4 (Leg@59e152): no such revision",
        "port 'target' is required", "needs key 'gps'", "cannot write telemetry key 'example.pos'",
        "key 'flag' is read but never written", "no port 'nope', only: memory"}) {
    EXPECT_TRUE(errors.contains(expected)) << expected;
  }
  EXPECT_FALSE(compile({.name = "shadow", .keys = {{"example.pos", Type::Float}}, .root = go_to(1)},
                       registry));
}

TEST_F(EngineTest, AnUnknownPortIsAnsweredWithThePortsThatAMissionGives) {
  registry.add(NodeManifest{.name = "OnKeys",
                            .kind = Kind::Action,
                            .description = "",
                            .ports = {in("pos", Type::Float, "", Ref{"example.pos"})},
                            .make = make<GoTo>});
  registry.add(NodeManifest{
      .name = "Bare", .kind = Kind::Action, .description = "", .ports = {}, .make = make<GoTo>});
  const auto errors = [this](const NodeDef& root) {
    return compile({.name = "old", .keys = {}, .root = root}, registry).error();
  };
  using Errors = std::vector<std::string>;
  EXPECT_EQ(errors(node("GoTo", {{"to", 1.0}, {"target", 1.0}, {"at", 1.0}})),
            Errors{"node 1 (GoTo): no port 'at', 'to', only: target, arrived, and 2 that default "
                   "to a key"});
  EXPECT_EQ(errors(node("OnKeys", {{"to", 1.0}})),
            Errors{"node 1 (OnKeys): no port 'to', only: 1 that defaults to a key"});
  EXPECT_EQ(errors(node("Bare", {{"to", 1.0}})), Errors{"node 1 (Bare): no port 'to', only: none"});
}

TEST_F(EngineTest, AnUnknownTypeIsAnsweredWithTheLongerNamesThatEndInIt) {
  registry.add<GoTo>("FarGoTo", "");
  const auto error = [this](const std::string& type) {
    return compile({.name = "old", .keys = {}, .root = node(type)}, registry).error();
  };
  EXPECT_EQ(error("To"),
            std::vector<std::string>{"node 1 (To): unknown node type. There is GoTo, FarGoTo"});
  EXPECT_EQ(error("oTo"), std::vector<std::string>{"node 1 (oTo): unknown node type"});
  EXPECT_EQ(error("Go"), std::vector<std::string>{"node 1 (Go): unknown node type"});
  EXPECT_EQ(error(""), std::vector<std::string>{"node 1 (): unknown node type"});
}

TEST_F(EngineTest, CompilerFlattensDepthFirstAndResolvesPorts) {
  const auto tree =
      compile({.name = "ok",
               .keys = {},
               .root = node("Sequence", {}, {node("Fallback", {}, {go_to(1)}), fixed("success")})},
              registry);
  ASSERT_TRUE(tree.has_value());
  ASSERT_EQ(tree->nodes.size(), 4);
  EXPECT_EQ(tree->nodes[0].children, (std::vector<std::size_t>{1, 3}));
  EXPECT_EQ(tree->nodes[2].manifest->name, "GoTo");
  EXPECT_EQ(std::get<Stored>(tree->nodes[2].ports[0]).value(), Value{1.0});
  EXPECT_TRUE(std::holds_alternative<std::size_t>(tree->nodes[2].ports[1]));
}

TEST_F(EngineTest, AMissionDrivesThePlatformAndThenNobodyCommandsIt) {
  start(node("Sequence", {}, {go_to(1), go_to(0.5)}));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_NEAR(platform.pos, 0.5, 0.11);
  EXPECT_EQ(platform.speed, -1.0);
  EXPECT_EQ(tick(), std::nullopt);
  EXPECT_EQ(platform.speed, std::nullopt);
  EXPECT_FALSE(seen<KeyWritten>().empty());
  EXPECT_EQ(seen<Fault>().size(), 2);
}

TEST_F(EngineTest, SequenceWithoutMemoryRechecksFromTheFirstChild) {
  start(node("Sequence", {{"memory", false}}, {go_to(0.3), go_to(0)}));
  EXPECT_EQ(run(), Status::Running);
  EXPECT_TRUE(faulted("stop 1"));
}

TEST_F(EngineTest, FallbackTriesTheNextChildAndPrivateKeysCarryValues) {
  const NodeDef arrive =
      node("Fallback", {},
           {fixed("failure"), node("GoTo", {{"target", 0.3}, {"arrived", Ref{"arrived"}}})});
  const NodeDef check = node("IsTrue", {{"flag", Ref{"arrived"}}});
  start(node("Sequence", {}, {arrive, check}), {{"arrived", Type::Bool}});
  EXPECT_EQ(run(), Status::Success);
  start(node("Sequence", {}, {check, arrive}), {{"arrived", Type::Bool}});
  EXPECT_EQ(run(), Status::Failure);
  EXPECT_TRUE(faulted("'flag' has no value"));
}

TEST_F(EngineTest, FallbackWithoutMemoryPreemptsWhenAnEarlierChildSucceeds) {
  const std::vector<NodeDef> children{
      node("IsTrue", {{"flag", Ref{"arrived"}}}),
      node("Parallel", {},
           {node("GoTo", {{"target", 0.3}, {"arrived", Ref{"arrived"}}}), fixed("running")})};
  start(node("Fallback", {}, children), {{"arrived", Type::Bool}});
  EXPECT_EQ(run(20), Status::Running);
  start(node("Fallback", {{"memory", false}}, children), {{"arrived", Type::Bool}});
  events.clear();
  EXPECT_EQ(run(20), Status::Success);
  EXPECT_TRUE(faulted("fixed stopped"));
}

TEST_F(EngineTest, EachTickTellsWhichNodesItVisitedAlsoOfABranchLeftAndTakenAgain) {
  const auto tick_at = [this](double shared) {
    events.clear();
    platform.ingest->push("example.shared", shared);
    EXPECT_EQ(tick(), Status::Running);
  };
  const NodeDef first = node("Sequence", {{"memory", false}},
                             {node("Past", {{"limit", 1.0}, {"pos", Ref{"example.shared"}}}),
                              node("Sees", {{"pos", Ref{"example.pos"}}}), fixed("running")});
  start(node("Fallback", {{"memory", false}}, {first, fixed("running")}));
  tick_at(2);
  EXPECT_EQ(visits(), (Visits{{0, 1, 2, 3, 4}}));
  tick_at(0);
  EXPECT_EQ(visits(), (Visits{{0, 1, 2, 5}}));
  EXPECT_FALSE(std::ranges::contains(seen<StatusChanged>(), 3, &StatusChanged::node));
  tick_at(0);
  EXPECT_EQ(visits(), (Visits{{0, 1, 2, 5}}));
  tick_at(2);
  EXPECT_EQ(visits(), (Visits{{0, 1, 2, 3, 4}}));
}

TEST_F(EngineTest, ATickThatHandsOverTellsTheVisitsOfEachTreeOnItsSideOfTheHandover) {
  engine.set_fallback(compiled(node("Sequence", {}, {fixed("running"), fixed("success")})));
  start(node("Sequence", {}, {fixed("success"), fixed("failure"), fixed("success")}));
  events.clear();
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(visits(), (Visits{{0, 1, 2}, {0, 1}}));
  const auto handover = std::ranges::find_if(events, [](const Event& event) {
    const auto* moved = std::get_if<PhaseChanged>(&event);
    return moved != nullptr && moved->to == Phase::Recovery;
  });
  const auto is_visited = [](const Event& event) { return std::holds_alternative<Visited>(event); };
  EXPECT_EQ(std::count_if(events.begin(), handover, is_visited), 1);
  EXPECT_EQ(std::count_if(handover, events.end(), is_visited), 1);
}

TEST_F(EngineTest, ATickThatTicksNoTreeTellsNoVisits) {
  tick();
  engine.set_time_limit(0.05);
  start(fixed("running"));
  tick();
  EXPECT_EQ(visits(), (Visits{{0}}));
  events.clear();
  EXPECT_EQ(tick(), Status::Failure);
  tick();
  EXPECT_EQ(visits(), Visits{});
}

TEST_F(EngineTest, AfterALiveEditTheVisitsAreThoseOfTheEditedTree) {
  start(legs({0, 5}));
  tick();
  EXPECT_EQ(visits(), (Visits{{0, 1, 2}}));
  events.clear();
  NodeDef longer = legs({0, 5});
  longer.children.insert(longer.children.begin(), named(9, fixed("success")));
  EXPECT_TRUE(engine.edit(compiled(longer)));
  tick();
  EXPECT_EQ(visits(), (Visits{{0, 1, 3}}));
}

TEST_F(EngineTest, ParallelFailsFastAndTheEngineStopsItsRunningChildren) {
  start(node("Parallel", {}, {fixed("success"), fixed("running")}));
  EXPECT_EQ(run(5), Status::Running);
  start(node("Parallel", {}, {go_to(5), fixed("failure")}));
  events.clear();
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("stop 1"));
  EXPECT_EQ(seen<StatusChanged>().back().status, Status::Failure);
  EXPECT_EQ(visits(), (Visits{{0, 1, 2}}));
}

TEST_F(EngineTest, ParallelSucceedsOnAsManyChildrenAsItIsToldAndStopsTheRest) {
  const auto some = [](std::int64_t successes, std::vector<NodeDef> children) {
    return node("Parallel", {{"successes", successes}}, std::move(children));
  };
  start(some(1, {fixed("running"), fixed("failure"), lines(2), fixed("running")}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(tick(), Status::Success);
  EXPECT_EQ(faults(), (std::vector<std::string>{"3 start", "3 line 1", "3 line 2",
                                                "1 fixed stopped", "4 fixed stopped"}));
  events.clear();
  start(some(2, {node("Count"), node("Raise"), lines(3)}));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 tick 1", "2 raised", "3 start", "3 line 1",
                                                "3 line 2", "3 line 3"}));
  events.clear();
  start(
      some(2, {node("Count"), fixed("running"), node("Sequence", {}, {lines(2), node("Count")})}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 tick 1", "4 start", "4 line 1", "4 line 2",
                                                "5 tick 1", "2 fixed stopped"}));
}

TEST_F(EngineTest, AParallelFailsWithAsManyFailuresAsItIsToldAndStopsTheRest) {
  const auto ends = [this](std::int64_t failures, std::vector<NodeDef> children) {
    events.clear();
    start(node("Parallel", {{"successes", std::int64_t{1}}, {"failures", failures}},
               std::move(children)));
    return tick();
  };
  EXPECT_EQ(ends(1, {fixed("running"), fixed("failure"), lines(1)}), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{"1 fixed stopped"});
  EXPECT_EQ(ends(1, {fixed("running"), fixed("success")}), Status::Success);
  EXPECT_EQ(ends(2, {fixed("running"), fixed("failure")}), Status::Running);
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(ends(2, {fixed("failure"), fixed("running"), fixed("failure")}), Status::Failure);
  EXPECT_EQ(ends(9, {fixed("failure"), fixed("failure")}), Status::Failure);
}

TEST_F(EngineTest, AParallelWithoutMemoryAsksEveryChildAgainInEveryTick) {
  const auto together = [this](std::vector<NodeDef> children,
                               std::map<std::string, Binding, std::less<>> ports = {}) {
    ports.emplace("memory", false);
    events.clear();
    start(node("Parallel", std::move(ports), std::move(children)));
  };
  together({node("Raise"), lines(2)});
  EXPECT_EQ(run(), Status::Success);
  EXPECT_EQ(faults(),
            (std::vector<std::string>{"1 raised", "2 start", "2 line 1", "1 raised", "2 line 2"}));
  together({node("Count"), fixed("running"), node("Count")},
           {{"successes", std::int64_t{1}}, {"failures", std::int64_t{3}}});
  EXPECT_EQ(run(5), Status::Running);
  EXPECT_TRUE(faulted("tick 5"));
  EXPECT_FALSE(faulted("fixed stopped"));
}

TEST_F(EngineTest, AParallelWithoutMemorySucceedsInATickInWhichEnoughChildrenDo) {
  for (const auto& [memory, ticks] : {std::pair{true, 3}, {false, 6}}) {
    start(node("Parallel", {{"memory", memory}}, {lines(2), lines(3)}));
    for (int before = 1; before < ticks; ++before) {
      EXPECT_EQ(tick(), Status::Running);
    }
    EXPECT_EQ(tick(), Status::Success);
  }
}

TEST_F(EngineTest, AParallelWithoutMemoryFailsWhenACheckNoLongerHolds) {
  for (const auto& [memory, result] :
       {std::pair{true, Status::Running}, {false, Status::Failure}}) {
    platform.silent = false;
    engine.stop();
    tick();
    tick();
    start(node("Parallel", {{"memory", memory}},
               {node("Sees", {{"pos", Ref{"example.pos"}}}), fixed("running")}));
    EXPECT_EQ(tick(), Status::Running);
    platform.silent = true;
    EXPECT_EQ(run(10), result);
  }
}

TEST_F(EngineTest, ACountThatAParallelCannotReachIsRefusedAtCompileAndFromAKeyAtTheTick) {
  const auto needs = [](Binding successes, std::vector<NodeDef> children) {
    return named(1, node("Parallel", {{"successes", std::move(successes)}}, std::move(children)));
  };
  const auto refusal = [this](NodeDef root) {
    const auto tree = compile({.name = "bad", .keys = {}, .root = std::move(root)}, registry);
    return tree ? std::vector<std::string>{} : tree.error();
  };
  const NodeDef one = named(2, fixed("running"));
  const NodeDef two = named(3, fixed("running"));
  EXPECT_EQ(refusal(needs(std::int64_t{0}, {one, two})).size(), 1);
  EXPECT_EQ(refusal(needs(std::int64_t{2}, {one, two})).size(), 0);
  EXPECT_EQ(refusal(needs(std::int64_t{3}, {one, two})),
            std::vector<std::string>{"node 1 (Parallel): port 'successes' is 3, with 2 children"});
  EXPECT_EQ(refusal(needs(std::int64_t{2}, {one})),
            std::vector<std::string>{"node 1 (Parallel): port 'successes' is 2, with 1 children"});

  const auto tree = compile(
      {.name = "key", .keys = {{"count", Type::Int}}, .root = needs(Ref{"count"}, {one, two})},
      registry, {"count"});
  ASSERT_TRUE(tree.has_value());
  Progress given;
  given.keys["count"] = Value{std::int64_t{3}};
  given.nodes.resize(tree->nodes.size());
  EXPECT_TRUE(engine.resume(*tree, given, 1));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{"0 port 'successes' is 3, with 2 children"});
}

TEST_F(EngineTest, FaultsFailTheNodeNotTheEngine) {
  start(node("Fallback", {}, {fixed("throw"), fixed("success")}));
  EXPECT_EQ(tick(), Status::Success);
  EXPECT_TRUE(faulted("boom"));
  EXPECT_TRUE(faulted("fixed stopped"));
  start(node("Parallel", {}, {go_to(5), go_to(-5)}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("cannot command key"));
}

TEST_F(EngineTest, ACommandPassesToTheNextNodeInTheTickInWhichItsWriterEnds) {
  const NodeDef once = node("Drive", {{"runs", false}});
  const auto leg = [](NodeDef ends) {
    return node("Parallel", {{"successes", 1}, {"failures", 1}},
                {node("Drive", {{"runs", true}}), std::move(ends)});
  };
  const NodeDef lost = node("Sequence", {}, {lines(2), fixed("failure")});
  for (const auto& [root, ticks] :
       std::vector<std::pair<NodeDef, int>>{{node("Sequence", {}, {leg(lines(2)), go_to(-5)}), 2},
                                            {node("Fallback", {}, {leg(lost), go_to(-5)}), 2},
                                            {node("Sequence", {}, {once, go_to(-5)}), 1},
                                            {node("Sequence", {}, {once, once, go_to(-5)}), 1}}) {
    events.clear();
    start(root);
    for (int before = 1; before < ticks; ++before) {
      EXPECT_EQ(tick(), Status::Running);
      EXPECT_EQ(platform.speed, 3.0);
    }
    EXPECT_EQ(tick(), Status::Running);
    EXPECT_EQ(platform.speed, -1.0);
    EXPECT_FALSE(faulted("cannot command key"));
    engine.stop();
  }
}

TEST_F(EngineTest, TwoChildrenOfAParallelClashOverACommandInEitherOrder) {
  const NodeDef once = node("Drive", {{"runs", false}});
  const NodeDef deep = node("Sequence", {}, {fixed("success"), once});
  const NodeDef again = node("Fallback", {}, {go_to(-5), go_to(-5)});
  for (const auto& [one, other] : std::vector<std::pair<NodeDef, NodeDef>>{{go_to(5), go_to(-5)},
                                                                           {once, go_to(5)},
                                                                           {deep, go_to(5)},
                                                                           {once, deep},
                                                                           {once, once},
                                                                           {go_to(5), again}}) {
    for (const auto& children : {std::vector{one, other}, std::vector{other, one}}) {
      events.clear();
      start(node("Parallel", {}, children));
      EXPECT_EQ(tick(), Status::Failure);
      EXPECT_TRUE(faulted("cannot command key"));
    }
  }
}

TEST_F(EngineTest, ANodeThatTookACommandOverKeepsItWhileItRuns) {
  const NodeDef once = node("Drive", {{"runs", false}});
  start(node("Sequence", {}, {once, node("Parallel", {{"successes", 1}}, {go_to(5), go_to(-5)})}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_TRUE(faulted("cannot command key"));
  EXPECT_EQ(platform.speed, 1.0);
}

TEST_F(EngineTest, ADecoratorCannotCommandWhatItsRunningChildDoes) {
  start(node("Trail", {}, {go_to(5)}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("node 1 (Trail) cannot command key 'cmd.speed': node 2 (GoTo) has it"));
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, ANodeCommandsAKeyOnceATickHoweverOftenItIsRun) {
  start(node("Twice", {}, {node("Drive", {{"runs", false}})}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("command key 'cmd.speed' was written twice in one tick"));
}

TEST_F(EngineTest, ARefusedCommandNamesBothNodes) {
  NodeDef use = named(7, node("Hurry", {}, {named(2, node("Drive", {{"runs", true}}))}));
  use.subtree = true;
  start(node("Parallel", {}, {use, go_to(5)}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted(
      "node 9 (GoTo) cannot command key 'cmd.speed': node 7/2 (Drive) has it, and nodes that run "
      "together cannot share a command"));
}

TEST_F(EngineTest, ARunningNodeKeepsItsCommandInTheTicksInWhichItWritesNothing) {
  const NodeDef one = nudge(1, 1);
  const NodeDef other = nudge(2, 2);
  for (const auto& children : {std::vector{one, other}, std::vector{other, one}}) {
    events.clear();
    start(node("Parallel", {}, children));
    EXPECT_EQ(tick(), Status::Running);
    EXPECT_EQ(tick(), Status::Failure);
    EXPECT_TRUE(faulted("cannot command key"));
    EXPECT_EQ(platform.speed, std::nullopt);
  }
}

TEST_F(EngineTest, ANodeKeepsItsCommandFromTheNodesBelowIt) {
  start(node("Lead", {}, {nudge(2, 2)}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("cannot command key"));
  EXPECT_EQ(platform.speed, 1.0);
}

TEST_F(EngineTest, ANodeLosesACommandThatIsTooOldToTheNextThatWritesIt) {
  const NodeDef one = nudge(1, 1, 6);
  for (const auto& [first, taken] : {std::pair{3, false}, {5, true}}) {
    const NodeDef other = nudge(2, first);
    for (const auto& children : {std::vector{one, other}, std::vector{other, one}}) {
      events.clear();
      start(node("Parallel", {}, children));
      for (int before = 1; before < first; ++before) {
        EXPECT_EQ(tick(), Status::Running);
      }
      EXPECT_EQ(tick(), taken ? Status::Running : Status::Failure);
      EXPECT_EQ(platform.speed, taken ? std::optional{2.0} : std::nullopt);
      EXPECT_EQ(faulted("cannot command key"), !taken);
      if (taken) {
        EXPECT_EQ(tick(), Status::Running);
        EXPECT_EQ(tick(), Status::Failure);
        EXPECT_TRUE(faulted("cannot command key"));
      }
    }
  }
}

TEST_F(EngineTest, ANodeThatWritesInEveryTickKeepsItsCommandPastTheMaxAge) {
  start(node("Parallel", {}, {nudge(2, 7), nudge(1, 1, 1)}));
  for (int before = 1; before < 7; ++before) {
    EXPECT_EQ(tick(), Status::Running);
  }
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("cannot command key"));
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, ANodeThatEndedHasGivenItsCommandUpInTheNextTick) {
  NodeDef again = nudge(1, 1, 100);
  again.ports["ends"] = 1;
  for (const NodeDef& ended : {node("Sequence", {}, {node("Drive", {{"runs", false}}), lines(9)}),
                               node("Frame", {}, {again})}) {
    events.clear();
    start(node("Parallel", {}, {ended, nudge(2, 2)}));
    EXPECT_EQ(tick(), Status::Running);
    EXPECT_EQ(tick(), Status::Running);
    EXPECT_FALSE(faulted("cannot command key"));
    EXPECT_EQ(platform.speed, 2.0);
  }
}

TEST_F(EngineTest, ALiveEditLeavesACommandWithTheNodeThatHasIt) {
  const NodeDef one = named(2, nudge(1, 1));
  const NodeDef other = named(3, nudge(2, 2));
  const auto together = [](std::vector<NodeDef> children) {
    return named(1, node("Parallel", {}, std::move(children)));
  };
  start(together({one, other}));
  tick();
  ASSERT_TRUE(engine.edit(compiled(together({named(4, fixed("running")), other, one}))));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("node 3 (Nudge) cannot command key 'cmd.speed': node 2 (Nudge) has it"));
  const NodeDef idle = named(4, fixed("running"));
  events.clear();
  start(together({one, idle, other}));
  tick();
  ASSERT_TRUE(engine.edit(compiled(together({idle, other}))));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_FALSE(faulted("cannot command key"));
  EXPECT_EQ(platform.speed, 2.0);
}

TEST_F(EngineTest, ALiveEditThatMovesAPortToAnotherKeyGivesTheCommandUp) {
  const std::map<std::string, Type, std::less<>> keys{{"other", Type::Float}};
  const auto led = [](std::map<std::string, Binding, std::less<>> ports) {
    return named(1, node("Parallel", {},
                         {named(2, node("Lead", std::move(ports), {named(3, fixed("running"))})),
                          named(4, nudge(2, 2))}));
  };
  start(led({}), keys);
  tick();
  ASSERT_TRUE(engine.edit(compiled(led({{"speed", Ref{"other"}}}), keys)));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_FALSE(faulted("cannot command key"));
  EXPECT_EQ(platform.speed, 2.0);
}

NodeDef survey_until_low() {
  return node(
      "Fallback", {{"memory", false}},
      {node("Sequence", {{"memory", false}}, {node("Past", {{"limit", 0.15}}), nudge(3, 1)}),
       go_to(5)});
}

TEST_F(EngineTest, ABranchThatPreemptsTakesTheCommandOver) {
  start(survey_until_low());
  tick();
  tick();
  EXPECT_EQ(platform.speed, 1.0);
  EXPECT_EQ(faults(), std::vector<std::string>{});
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, 3.0);
  const std::string stopped = std::format("4 stop {}", std::to_underlying(StopReason::Preempted));
  EXPECT_EQ(faults(), std::vector<std::string>{stopped});
  tick();
  EXPECT_EQ(platform.speed, 3.0);
}

TEST_F(EngineTest, ABranchThatEndsLeavesTheCommandWithTheNodeThatRunsOn) {
  const NodeDef once = node("Drive", {{"runs", false}});
  const NodeDef lost = node("Sequence", {}, {once, fixed("failure")});
  for (const auto& [type, step] : {std::pair{"Sequence", once}, {"Fallback", lost}}) {
    const auto behind = [&](std::vector<NodeDef> children) {
      return node(type, {{"memory", false}},
                  {step, node("Parallel", {{"failures", 1}}, std::move(children))});
    };
    for (const auto& children :
         {std::vector{nudge(1, 1), nudge(2, 2)}, std::vector{nudge(2, 2), nudge(1, 1)}}) {
      events.clear();
      start(behind(children));
      EXPECT_EQ(tick(), Status::Running);
      EXPECT_FALSE(faulted("cannot command key"));
      EXPECT_EQ(tick(), Status::Failure);
      EXPECT_TRUE(faulted("cannot command key"));
    }
    events.clear();
    start(behind({nudge(1, 1, 100), nudge(2, 5)}));
    for (int ticks = 0; ticks < 5; ++ticks) {
      EXPECT_EQ(tick(), Status::Running);
    }
    EXPECT_FALSE(faulted("cannot command key"));
    EXPECT_EQ(platform.speed, 2.0);
  }
}

TEST_F(EngineTest, ANodeThatCommandsInsteadOfTickingItsChildTakesTheCommandOver) {
  start(node("Leash", {}, {go_to(5)}));
  tick();
  tick();
  EXPECT_EQ(platform.speed, 1.0);
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, 0.0);
  EXPECT_EQ(faults(), std::vector<std::string>{
                          std::format("1 stop {}", std::to_underlying(StopReason::Preempted))});
}

TEST_F(EngineTest, ABranchThatPreemptsUnderAParallelLeavesNothingToASibling) {
  platform.pos = 0;
  start(node("Parallel", {}, {survey_until_low(), fixed("running")}));
  for (int ticks = 0; ticks < 4; ++ticks) {
    EXPECT_EQ(tick(), Status::Running);
  }
  EXPECT_EQ(platform.speed, 3.0);
  for (const int first : {2, 3, 4}) {
    const NodeDef sibling = nudge(-2, first);
    for (const auto& children :
         {std::vector{survey_until_low(), sibling}, std::vector{sibling, survey_until_low()}}) {
      engine.stop();
      platform.pos = 0;
      tick();
      events.clear();
      start(node("Parallel", {}, children));
      for (int before = 1; before < first; ++before) {
        EXPECT_EQ(tick(), Status::Running);
      }
      EXPECT_EQ(tick(), Status::Failure);
      EXPECT_TRUE(faulted("cannot command key"));
      EXPECT_NE(platform.speed, -2.0);
    }
  }
}

TEST_F(EngineTest, ANodeThatUsesASubtreeEndsAsTheSubtreeDoes) {
  for (const auto& [says, status] : {std::pair{"success", Status::Success},
                                     {"failure", Status::Failure},
                                     {"running", Status::Running}}) {
    NodeDef use = node("Any", {}, {named(1, fixed(says))});
    use.subtree = true;
    engine.stop();
    start(use);
    EXPECT_EQ(tick(), status) << says;
  }
}

TEST_F(EngineTest, EveryNodeSeesTheTicksOneTime) {
  start(
      node("Parallel", {},
           {node("Clock", {{"runs", true}}), node("Clock", {{"runs", false}}), fixed("failure")}));
  EXPECT_EQ(engine.tick(7.5), Status::Failure);
  EXPECT_EQ(faults(),
            (std::vector<std::string>{"1 7.500000", "2 7.500000", "2 7.500000", "1 7.500000"}));
}

TEST_F(EngineTest, ChildrenStopBeforeTheirParentUnlessItThrew) {
  const NodeDef both =
      node("Parallel", {}, {node("Frame", {}, {fixed("running")}), fixed("running")});
  start(node("Frame", {}, {both}));
  tick();
  engine.stop();
  tick();
  EXPECT_EQ(faults(), (std::vector<std::string>{"3 fixed stopped", "2 frame stopped",
                                                "4 fixed stopped", "0 frame stopped"}));
  events.clear();
  start(node("Frame", {{"throws", true}}, {both}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), (std::vector<std::string>{"0 boom", "0 frame stopped", "3 fixed stopped",
                                                "2 frame stopped", "4 fixed stopped"}));
}

TEST_F(EngineTest, AThrowFromAStopIsAFaultAndTheStopCounts) {
  start(node("Parallel", {}, {node("Clumsy", {{"runs", true}}), fixed("running")}));
  tick();
  engine.stop();
  tick();
  tick();
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 dropped it", "2 fixed stopped"}));
  events.clear();
  start(node("Clumsy", {{"runs", false}}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{"0 dropped it"});
}

TEST_F(EngineTest, ANodeObjectLivesForOneRunOfItsTree) {
  const NodeDef again = node("Fallback", {{"memory", false}}, {node("Count"), fixed("running")});
  start(again);
  tick();
  tick();
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 tick 1", "1 tick 2"}));
  start(again);
  events.clear();
  tick();
  EXPECT_TRUE(faulted("tick 1"));
  engine.set_fallback(compiled(node("Count")));
  for (int flight = 0; flight < 2; ++flight) {
    start(fixed("failure"));
    events.clear();
    EXPECT_EQ(tick(), Status::Failure);
    EXPECT_EQ(faults().back(), "0 tick 1");
  }
}

TEST_F(EngineTest, AThrowFromATickIsReportedBeforeTheThrowFromItsStop) {
  start(node("Clumsy", {{"runs", true}, {"breaks", true}}));
  EXPECT_EQ(tick(), Status::Failure);
  tick();
  EXPECT_EQ(faults(), (std::vector<std::string>{"0 the real reason", "0 dropped it"}));
}

TEST_F(EngineTest, AStopBetweenTwoTicksReleasesEveryCommandBeforeTheNextSend) {
  start(node("Drive", {{"runs", true}}));
  tick();
  EXPECT_EQ(platform.speed, 3.0);
  engine.stop();
  tick();
  EXPECT_EQ(platform.speed, std::nullopt);
  EXPECT_EQ(faults(), std::vector<std::string>{"0 stopped at 3.0"});

  start(node("Drive", {{"runs", true}}));
  tick();
  start(fixed("running"));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, AStopLeavesTheTelemetry) {
  platform.silent = true;
  start(node("Drive", {{"runs", true}}));
  tick();
  engine.stop();
  start(node("Sees", {{"pos", Ref{"example.pos"}}}));
  EXPECT_EQ(tick(), Status::Success);
}

TEST_F(EngineTest, WhatATreeCommandsInItsLastTickIsSentOnce) {
  start(node("Drive", {{"runs", false}}));
  EXPECT_EQ(tick(), Status::Success);
  EXPECT_EQ(platform.speed, 3.0);
  tick();
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, ACommandThatAFlyingTreeStopsWritingIsReleasedAfterItsMaxAge) {
  start(node("Sequence", {}, {node("Drive", {{"runs", false}}), fixed("running")}));
  for (int held = 0; held < 3; ++held) {
    tick();
    EXPECT_EQ(platform.speed, 3.0);
  }
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, ABranchThatPreemptsLeavesNoCommandOfTheNodeItStops) {
  const NodeDef low = node("Sequence", {{"memory", false}},
                           {node("Past", {{"limit", 0.15}}), node("Drive", {{"runs", true}})});
  start(node("Fallback", {{"memory", false}}, {low, node("Dive", {{"fails_in", 100}})}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.depth, 50.0);
  EXPECT_EQ(platform.speed, 2.0);
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.depth, std::nullopt);
  EXPECT_EQ(platform.speed, 3.0);
}

TEST_F(EngineTest, ANodeStoppedInTheTickInWhichItCommandedLeavesNoCommand) {
  start(node(
      "Sequence", {},
      {node("Parallel", {{"successes", 1}}, {node("Dive", {{"fails_in", 100}}), fixed("success")}),
       fixed("running")}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.depth, std::nullopt);
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, ANodeStoppedAsTheMissionEndsLeavesNoCommand) {
  for (const auto& [says, ends] :
       {std::pair{"success", Status::Success}, {"failure", Status::Failure}}) {
    start(node("Parallel", {{"successes", 1}, {"failures", 1}},
               {node("Dive", {{"fails_in", 100}}), fixed(says)}));
    EXPECT_EQ(tick(), ends);
    EXPECT_EQ(platform.depth, std::nullopt);
  }
}

TEST_F(EngineTest, AStoppedNodeLeavesWhatAnotherHasWrittenSince) {
  const NodeDef over =
      node("Sequence", {{"memory", false}}, {node("Past", {{"limit", 0.2}}), fixed("running")});
  const NodeDef legs =
      node("Sequence", {{"memory", false}}, {node("Drive", {{"runs", false}}), nudge(1, 1, 100)});
  start(node("Fallback", {{"memory", false}}, {over, legs}));
  tick();
  EXPECT_EQ(platform.speed, 1.0);
  tick();
  EXPECT_EQ(platform.speed, 3.0);
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, 3.0);
}

TEST_F(EngineTest, ANodeThatALiveEditTakesOutLeavesNoCommand) {
  const NodeDef dive = named(2, node("Dive", {{"fails_in", 100}}));
  const NodeDef drive = named(3, node("Drive", {{"runs", true}}));
  start(named(1, node("Sequence", {}, {dive})));
  tick();
  EXPECT_EQ(platform.depth, 50.0);
  ASSERT_TRUE(engine.edit(compiled(named(1, node("Sequence", {}, {drive})))));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.depth, std::nullopt);
  EXPECT_EQ(platform.speed, 3.0);
}

TEST_F(EngineTest, NothingOfAFailedMissionIsSentOnceItHasFailed) {
  engine.set_fallback(compiled(node("Drive", {{"runs", true}})));
  for (const bool throws : {false, true}) {
    start(node("Dive", {{"fails_in", 2}, {"throws", throws}}));
    EXPECT_EQ(tick(), Status::Running);
    EXPECT_EQ(platform.depth, 50.0);
    EXPECT_EQ(platform.speed, 2.0);
    EXPECT_EQ(tick(), Status::Failure);
    EXPECT_EQ(platform.depth, std::nullopt);
    EXPECT_EQ(platform.speed, 3.0);
    EXPECT_EQ(tick(), Status::Running);
    EXPECT_EQ(platform.depth, std::nullopt);
    EXPECT_EQ(platform.speed, 3.0);
  }
}

TEST_F(EngineTest, AMissionPastItsTimeLimitHandsOverWithoutATickOfItsCommands) {
  engine.set_time_limit(0.15);
  engine.set_fallback(compiled(node("Drive", {{"runs", true}})));
  start(node("Dive", {{"fails_in", 100}}));
  tick();
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.depth, 50.0);
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(platform.depth, std::nullopt);
  EXPECT_EQ(platform.speed, 3.0);
}

TEST_F(EngineTest, AFallbackTreeThatEndsAtTheHandoverIsSentOnceAndThenNobodyCommands) {
  engine.set_fallback(compiled(node("Drive", {{"runs", false}})));
  start(node("Dive", {{"fails_in", 1}}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(platform.speed, 3.0);
  EXPECT_EQ(platform.depth, std::nullopt);
  EXPECT_FALSE(engine.active());
  EXPECT_EQ(seen<PhaseChanged>().back().cause, Cause::Completed);
  EXPECT_EQ(tick(), std::nullopt);
  EXPECT_EQ(platform.speed, std::nullopt);
}

TEST_F(EngineTest, AnEngineThatEndsTellsEveryIoThatNobodyCommands) {
  const auto end_after_a_tick = [this](bool runs) {
    Engine brief{registry};
    brief.start(compiled(node("Drive", {{"runs", runs}})));
    brief.tick(0.1);
    EXPECT_EQ(platform.speed, 3.0);
  };
  end_after_a_tick(true);
  EXPECT_EQ(platform.speed, std::nullopt);
  end_after_a_tick(false);
  EXPECT_EQ(platform.speed, std::nullopt);
}

// docs: safe
class Thruster : public Io {
 public:
  explicit Thruster(double& force) : force_{&force} {}
  void send(const Commands& commands) override {
    *force_ = commands.value_or("example.force", 0.0);
  }

 private:
  double* force_;
};
// docs: end safe

TEST(Engine, AnIoThatThrowsWhileMakingItselfSafeIsAFaultAndTheNextIoIsStillSafe) {
  struct Winch : Io {
    void send(const Commands& commands) override {
      if (commands.get("example.winch") == nullptr) {
        throw std::runtime_error("the winch is jammed");
      }
    }
  };
  struct Work : Action {
    Out<double> winch{this, "winch", "", Ref{"example.winch"}};
    Out<double> force{this, "force", "", Ref{"example.force"}};
    Status on_tick(TickContext& ctx) override {
      winch.set(ctx, 1);
      force.set(ctx, 2);
      return Status::Running;
    }
  };
  double force = 0;
  Registry registry;
  registry.add<Work>("Work", "");
  registry.add(IoManifest{.name = "winch",
                          .description = "",
                          .telemetry = {},
                          .commands = {command("example.winch", Type::Float, "", 1)},
                          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Winch>();
                          }});
  registry.add(IoManifest{.name = "thruster",
                          .description = "",
                          .telemetry = {},
                          .commands = {command("example.force", Type::Float, "", 1)},
                          .make = [&force](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Thruster>(force);
                          }});
  auto tree = compile({.name = "test", .keys = {}, .root = node("Work")}, registry);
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
  engine.tick(0.1);
  EXPECT_EQ(force, 2);
  EXPECT_EQ(faults, std::vector<std::string>{});
  engine.stop();
  engine.tick(0.2);
  EXPECT_EQ(force, 0);
  EXPECT_EQ(faults, std::vector<std::string>{"the winch is jammed"});
}

TEST_F(EngineTest, TheSizeOfAMissionCountsItsPathsAndTheNamesOfItsKeys) {
  const auto refusal = [this](TreeDef body, int uses) {
    Library library{{"0", std::move(body)}};
    const auto use = [](int inner) { return named(kMaxId, node(std::to_string(inner))); };
    for (int level = 1; level < uses; ++level) {
      const std::string name = std::to_string(level);
      library[name] = {.name = name, .keys = {}, .root = use(level - 1)};
    }
    const auto whole =
        expand({.name = "test", .keys = {}, .root = use(uses - 1)}, library, registry);
    return whole ? "" : whole.error().front();
  };
  const std::string full =
      "the keys, ports, paths and faults take more than 4 MiB with subtrees written out";
  const TreeDef wide{.name = "0",
                     .keys = {},
                     .root = node("Sequence", {}, std::vector<NodeDef>(9000, node("Any")))};
  EXPECT_EQ(refusal(wide, 1), "");
  EXPECT_EQ(refusal(wide, 90), full);
  TreeDef keyed{.name = "0", .keys = {}, .root = node("Any")};
  for (int key = 0; key < 5000; ++key) {
    keyed.keys.emplace(std::to_string(key), Type::Int);
  }
  EXPECT_EQ(refusal(keyed, 1), "");
  EXPECT_EQ(refusal(keyed, 90), full);
}

TEST_F(EngineTest, TheSizeOfAMissionCountsItsFaults) {
  constexpr std::size_t kMost = std::size_t{4} << 20U;
  const std::string longest(1000, 'x');
  const auto faults_of = [this](const TreeDef& mission) {
    const auto whole = expand(mission, {}, registry);
    return whole ? std::vector<std::string>{} : whole.error();
  };
  TreeDef unbound{.name = "test", .keys = {}, .root = node("Any")};
  TreeDef doubled = unbound;
  for (int fault = 0; fault < 9000; ++fault) {
    unbound.root.ports.emplace(std::to_string(fault), Ref{"#" + longest});
    const std::string name = std::to_string(fault) + longest;
    doubled.keys.emplace(name, Type::Int);
    doubled.interface.push_back({.name = name,
                                 .direction = Port::Direction::In,
                                 .type = Type::Int,
                                 .description = "",
                                 .fallback = {}});
  }
  for (const TreeDef& mission : {unbound, doubled}) {
    const std::vector<std::string> faults = faults_of(mission);
    std::size_t size = 0;
    for (const std::string& fault : faults) {
      size += fault.size();
    }
    EXPECT_GT(faults.size(), 1000);
    EXPECT_LT(size, kMost + (2 * longest.size()));
    EXPECT_EQ(faults.back(),
              "the keys, ports, paths and faults take more than 4 MiB with subtrees written out");
  }
}

TEST_F(EngineTest, ASubtreesPortTakesWhatANodesPortTakes) {
  const auto refusals = [this](const std::string& type, const auto& ports) {
    const std::map<std::string, Type, std::less<>> keys{{"flag", Type::Bool}};
    TreeDef use{.name = "Use",
                .keys = {},
                .root = node(type),
                .interface = registry.find_node(type)->ports};
    for (const Port& port : use.interface) {
      use.root.ports.emplace(port.name, Ref{port.name});
    }
    const auto tree = compile({.name = "test", .keys = keys, .root = node(type, ports)}, registry);
    const auto whole = expand({.name = "test", .keys = keys, .root = named(1, node("Use", ports))},
                              {{"Use", use}}, registry);
    return std::pair{tree ? "" : tree.error().front(), whole ? "" : whole.error().front()};
  };
  struct Case {
    std::string type;
    std::map<std::string, Binding, std::less<>> ports;
    std::string refusal;
  };
  for (const auto& [type, ports, refusal] : std::vector<Case>{
           {"GoTo", {}, "port 'target' is required"},
           {"GoTo", {{"target", "north"}}, "port 'target' holds \"north\", not the float wanted"},
           {"GoTo", {{"target", 2000}}, "port 'target' must be within a kilometre"},
           {"GoTo", {{"target", Ref{"flag"}}}, "port 'target' is a float but key 'flag' is a bool"},
           {"GoTo",
            {{"target", 5}, {"arrived", true}},
            "port 'arrived' is an output and cannot take a literal"},
           {"Sees",
            {{"pos", Ref{"flag"}}},
            "port 'pos' is a optional<float> but key 'flag' is a bool"}}) {
    EXPECT_EQ(refusals(type, ports), (std::pair{std::format("node 1 ({}): {}", type, refusal),
                                                std::format("node 1 (Use): {}", refusal)}));
  }
  for (const auto& [type, ports, refusal] :
       std::vector<Case>{{"GoTo", {{"target", 5}, {"arrived", Ref{"flag"}}}, ""},
                         {"GoTo", {{"target", 5}, {"speed", Unbound{}}}, ""},
                         {"Sees", {}, ""},
                         {"Sees", {{"pos", Ref{"example.pos"}}}, ""}}) {
    EXPECT_EQ(refusals(type, ports), (std::pair{refusal, refusal}));
  }
  const Type flag = Type::Bool;
  EXPECT_FALSE(fit_binding(out("maybe", type_of<std::optional<bool>>(), ""), Ref{"flag"}, &flag));
}

TEST_F(EngineTest, APortsCheckRefusesALiteralAtCompileAndAKeysValueAtTheTick) {
  const auto far = compile({.name = "far", .keys = {}, .root = go_to(2000)}, registry);
  ASSERT_FALSE(far.has_value());
  EXPECT_EQ(far.error(),
            std::vector<std::string>{"node 1 (GoTo): port 'target' must be within a kilometre"});
  start(go_to(5));
  EXPECT_EQ(tick(), Status::Running);
  platform.ingest->push("example.pos", 5000.0);
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(faulted("input port 'pos' must be within a kilometre"));
}

TEST_F(EngineTest, AnIntTooLargeForItsPortOrFieldIsRefusedAtCompile) {
  const NodeDef large = node(
      "Survey", {{"lines", std::int64_t{99999999999}}, {"plan", Record{{"passes", Value{256}}}}});
  const auto refused = compile({.name = "large", .keys = {}, .root = large}, registry);
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(
      refused.error(),
      (std::vector<std::string>{
          "node 1 (Survey): port 'lines' holds 99999999999, not an int from -2147483648 to "
          "2147483647",
          "node 1 (Survey): port 'plan' field 'passes' holds 256, not an int from 0 to 255"}));
  start(node("Survey", {{"lines", 256}, {"plan", Record{{"passes", Value{255}}}}}));
  EXPECT_EQ(tick(), Status::Success);
}

TEST_F(EngineTest, AnOptionalInputReadsNothingWhenUnboundOrItsKeyHasNoValue) {
  start(node("Sees"));
  EXPECT_EQ(tick(), Status::Failure);
  start(node("Sees", {{"pos", std::int64_t{3}}}));
  EXPECT_EQ(tick(), Status::Success);
  start(node("Sees", {{"pos", Ref{"example.pos"}}}));
  EXPECT_EQ(tick(), Status::Success);
  platform.silent = true;
  tick();
  now += 1;
  start(node("Sees", {{"pos", Ref{"example.pos"}}}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_TRUE(seen<Fault>().empty());

  const auto wrong = compile({.name = "wrong",
                              .keys = {{"flag", Type::Bool}},
                              .root = node("Sees", {{"pos", Ref{"flag"}}})},
                             registry);
  ASSERT_FALSE(wrong.has_value());
  EXPECT_TRUE(
      testing::PrintToString(wrong.error()).contains("is a optional<float> but key 'flag'"));
}

TEST_F(EngineTest, StaleTelemetryReadsAsUnsetAndBadSamplesAreFaults) {
  start(go_to(5));
  EXPECT_EQ(tick(), Status::Running);
  platform.silent = true;
  EXPECT_EQ(run(), Status::Failure);
  EXPECT_TRUE(faulted("'pos' has no value"));
  events.clear();
  platform.ingest->push("example.pos", std::string{"here"});
  tick();
  EXPECT_EQ(seen<Fault>().size(), 1);
}

TEST_F(EngineTest, AnIoPushesOnlyTheTelemetryItDeclares) {
  Ingest* other = nullptr;
  registry.add(IoManifest{.name = "other",
                          .description = "",
                          .telemetry = {telemetry("other.depth", Type::Float, "metres")},
                          .commands = {},
                          .make = [&other](Ingest& ingest, const Settings& /*settings*/) {
                            other = &ingest;
                            return std::make_unique<Io>();
                          }});
  std::vector<std::string> said;
  std::map<std::string, Value> written;
  Engine both{registry, [&](double /*now*/, const std::vector<Event>& batch) {
                for (const Event& event : batch) {
                  if (const auto* fault = std::get_if<Fault>(&event)) {
                    said.push_back(fault->what);
                  } else if (const auto* key = std::get_if<KeyWritten>(&event)) {
                    written.insert_or_assign(key->key, key->value->value());
                  }
                }
              }};
  platform.pos = 4;
  both.tick(0.1);
  other->push("other.depth", 2.0);
  other->push("example.pos", 9.0);
  other->push("example.pos", 9.0);
  other->push("other.dpeth", 9.0);
  platform.ingest->push("cmd.speed", 9.0);
  both.tick(0.2);
  EXPECT_EQ(said, (std::vector<std::string>{
                      "Io 'fake' pushed 'cmd.speed', which it does not declare as telemetry",
                      "Io 'other' pushed 'example.pos', which it does not declare as telemetry",
                      "Io 'other' pushed 'other.dpeth', which it does not declare as telemetry"}));
  EXPECT_EQ(written, (std::map<std::string, Value>{{"example.pos", 4.0}, {"other.depth", 2.0}}));
  both.tick(0.3);
  EXPECT_EQ(said.size(), 3);
}

TEST_F(EngineTest, StopAndReplaceStopRunningActions) {
  start(go_to(5));
  tick();
  engine.stop();
  EXPECT_EQ(tick(), std::nullopt);
  EXPECT_TRUE(faulted("stop 2"));
  start(go_to(5));
  tick();
  events.clear();
  EXPECT_FALSE(engine.start(compiled(go_to(-5))));
  tick();
  EXPECT_EQ(platform.speed, 1.0);
  EXPECT_TRUE(engine.start(compiled(go_to(-5)), true));
  tick();
  EXPECT_TRUE(faulted("stop 2"));
  EXPECT_EQ(platform.speed, -1.0);
}

TEST_F(EngineTest, AFailedMissionHandsOverToTheFallbackTree) {
  engine.set_fallback(compiled(go_to(0.3)));
  start(node("Sequence", {}, {go_to(0.2), fixed("failure")}));
  EXPECT_EQ(run(), Status::Failure);
  EXPECT_TRUE(engine.active());
  EXPECT_EQ(run(), Status::Success);
  EXPECT_NEAR(platform.pos, 0.3, 0.15);
  EXPECT_FALSE(engine.active());
  const std::vector<PhaseChanged> changes = seen<PhaseChanged>();
  ASSERT_EQ(changes.size(), 3);
  EXPECT_EQ(changes[0].to, Phase::Mission);
  EXPECT_EQ(changes[1].to, Phase::Recovery);
  EXPECT_EQ(changes[1].cause, Cause::Failed);
  EXPECT_EQ(changes[2].to, Phase::Idle);

  engine.set_fallback(compiled(go_to(5)));
  start(fixed("failure"));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_TRUE(engine.start(compiled(go_to(0.3))));
  EXPECT_EQ(run(), Status::Success);
}

TEST_F(EngineTest, FliesTheFallbackTreeOnItsOwnWhenNothingRuns) {
  EXPECT_FALSE(engine.fall_back({.name = "lost", .restarts = 1}, "killed"));
  engine.set_fallback(compiled(go_to(0.3)));
  start(go_to(5));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_FALSE(engine.fall_back({.name = "lost", .restarts = 1}, "killed"));
  engine.stop();
  EXPECT_TRUE(engine.fall_back({.name = "lost", .restarts = 1}, "killed"));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_EQ(seen<PhaseChanged>().at(2).cause, Cause::Restart);
  EXPECT_FALSE(engine.active());

  engine.set_fallback(compiled(fixed("running")));
  EXPECT_TRUE(engine.fall_back({.name = "lost", .restarts = 2, .hash = "three"}, "killed"));
  EXPECT_EQ(run(200), Status::Running);
  EXPECT_EQ(engine.mission(), (Mission{Phase::Recovery, "lost", 2, "three"}));
  start(go_to(5));
  EXPECT_FALSE(engine.start({}, true));
  EXPECT_EQ(engine.mission(), (Mission{Phase::Mission, "test", 0}));
  engine.stop();
  EXPECT_EQ(engine.mission(), Mission{});
}

TEST_F(EngineTest, KnowsWhichRevisionFliesUntilAnEditMakesItAnother) {
  Tree saved = compiled(go_to(5));
  saved.hash = "one";
  engine.set_fallback(compiled(go_to(5)));
  engine.start(saved);
  tick();
  EXPECT_EQ(engine.mission().hash, "one");
  EXPECT_TRUE(engine.edit(compiled(fixed("failure"))));
  EXPECT_EQ(engine.mission().hash, "");
  engine.stop();
  saved = compiled(fixed("failure"));
  saved.hash = "two";
  engine.start(saved);
  tick();
  EXPECT_EQ(engine.mission(), (Mission{Phase::Recovery, "test", 0, "two"}));
}

TEST_F(EngineTest, NamesTheTelemetryATreeRequiresThatHasNoValue) {
  struct Reads : Condition {
    In<double> needed{this, "needed", ""};
    In<std::optional<double>> optional{this, "optional", "", Ref{"example.optional"}};
    In<double> commanded{this, "commanded", "", Ref{"cmd.speed"}};
    In<bool> flag{this, "flag", "", true};
    bool evaluate([[maybe_unused]] TickContext& ctx) override { return true; }
  };
  Registry sensors;
  add_composites(sensors);
  sensors.add<Reads>("Reads", "");
  sensors.add<Raise>("Raise", "");
  sensors.add<IsTrue>("IsTrue", "");
  Ingest* from_sensors = nullptr;
  sensors.add(IoManifest{.name = "sensors",
                         .description = "",
                         .telemetry = {telemetry("example.a", Type::Float, "", 1),
                                       telemetry("example.b", Type::Float, "", 1),
                                       telemetry("example.optional", Type::Float, ""),
                                       telemetry("example.unread", Type::Float, "")},
                         .commands = {command("cmd.speed", Type::Float, "", 1)},
                         .make = [&from_sensors](Ingest& ingest, const Settings&) {
                           from_sensors = &ingest;
                           ingest.push("example.a", 1.0);
                           return std::make_unique<Io>();
                         }});
  const auto tree = compile({.name = "reads",
                             .keys = {{"flag", Type::Bool}},
                             .root = node("Sequence", {},
                                          {node("Raise", {{"flag", Ref{"flag"}}}),
                                           node("IsTrue", {{"flag", Ref{"flag"}}}),
                                           node("Reads", {{"needed", Ref{"example.b"}}}),
                                           node("Reads", {{"needed", Ref{"example.a"}}}),
                                           node("Reads", {{"needed", Ref{"example.b"}}})})},
                            sensors);
  ASSERT_TRUE(tree) << testing::PrintToString(tree.error());
  using Names = std::vector<std::string>;
  Engine fresh{sensors};
  EXPECT_EQ(fresh.required_telemetry_without_value(*tree), Names{"example.b"});
  fresh.tick(0);
  from_sensors->push("example.b", 1.0);
  EXPECT_EQ(fresh.required_telemetry_without_value(*tree), Names{});
  fresh.tick(0.5);
  EXPECT_EQ(fresh.required_telemetry_without_value(*tree), Names{});
  fresh.tick(1.2);
  EXPECT_EQ(fresh.required_telemetry_without_value(*tree), Names{"example.a"});
}

TEST_F(EngineTest, AMissionIsRefusedWhileItsFallbackTreeCannotBeMade) {
  bool broken = false;
  registry.add({.name = "Fragile",
                .kind = Kind::Action,
                .description = "",
                .ports = make<Fixed>()->ports(),
                .make = [&broken]() -> std::unique_ptr<Node> {
                  if (broken) {
                    throw std::runtime_error("no such device");
                  }
                  return make<Fixed>();
                }});
  engine.set_fallback(compiled(node("Fragile", {{"says", "running"}})));
  start(node("Sequence", {}, {fixed("running")}));
  engine.set_fallback(compiled(node("Fragile", {{"says", "running"}})));
  broken = true;
  EXPECT_THROW(engine.set_fallback(compiled(node("Fragile", {{"says", "running"}}))),
               std::runtime_error);
  start(fixed("failure"));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(engine.mission(), (Mission{Phase::Recovery, "test", 0}));

  EXPECT_THROW(start(go_to(5)), std::runtime_error);
  EXPECT_EQ(tick(), Status::Running);
  engine.stop();
  try {
    engine.fall_back({.name = "lost"}, "killed");
    ADD_FAILURE();
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(),
                 "the fallback tree cannot be made: node type 'Fragile' cannot be made: no such "
                 "device");
  }
  EXPECT_EQ(engine.mission(), Mission{});
  broken = false;
  EXPECT_TRUE(engine.fall_back({.name = "lost"}, "killed"));
}

TEST_F(EngineTest, TheNodesOfATreeAreGoneOnceTheEngineIsIdle) {
  struct Holder : Action {
    explicit Holder(std::shared_ptr<int> device) : held{std::move(device)} {}
    Status on_tick(TickContext& /*ctx*/) override { return Status::Running; }
    std::shared_ptr<int> held;
  };
  const auto device = std::make_shared<int>();
  registry.add(
      {.name = "Holder", .kind = Kind::Action, .description = "", .ports = {}, .make = [&device] {
         if (device.use_count() > 1) {
           throw std::runtime_error("device busy");
         }
         return std::make_unique<Holder>(device);
       }});
  engine.set_fallback(compiled(node("Holder")));
  EXPECT_TRUE(engine.fall_back({.name = "lost"}, "killed"));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_THROW(start(go_to(5)), std::runtime_error);
  EXPECT_EQ(engine.mission().phase, Phase::Recovery);
  engine.stop();
  start(go_to(5));
  EXPECT_EQ(engine.mission().phase, Phase::Mission);

  engine.stop();
  Tree alone = compiled(node("Holder"));
  alone.wants_fallback = false;
  EXPECT_TRUE(engine.start(std::move(alone)));
}

TEST_F(EngineTest, NoFallbackFollowsAMissionThatWantsNone) {
  int made = 0;
  bool broken = false;
  registry.add({.name = "Fragile",
                .kind = Kind::Action,
                .description = "",
                .ports = make<Fixed>()->ports(),
                .make = [&]() -> std::unique_ptr<Node> {
                  if (broken) {
                    throw std::runtime_error("no such device");
                  }
                  ++made;
                  return make<Fixed>();
                }});
  const Tree last_resort = compiled(node("Fragile", {{"says", "running"}}));
  const auto alone = [this](NodeDef root) {
    Tree tree = compiled(std::move(root));
    tree.wants_fallback = false;
    return tree;
  };
  engine.set_fallback(last_resort);
  EXPECT_TRUE(engine.start(alone(node("Sequence", {}, {go_to(0.2), fixed("failure")}))));
  EXPECT_EQ(engine.mission(),
            (Mission{.phase = Phase::Mission, .name = "test", .wants_fallback = false}));
  EXPECT_EQ(run(), Status::Failure);
  EXPECT_FALSE(engine.active());
  EXPECT_EQ(seen<PhaseChanged>().back().to, Phase::Idle);
  EXPECT_EQ(seen<PhaseChanged>().back().cause, Cause::Failed);
  EXPECT_EQ(tick(), std::nullopt);
  EXPECT_EQ(platform.speed, std::nullopt);
  EXPECT_EQ(made, 0);

  start(fixed("running"));
  EXPECT_FALSE(engine.edit(alone(fixed("running"))));
  EXPECT_TRUE(engine.start(alone(fixed("running")), true));
  EXPECT_FALSE(engine.edit(compiled(fixed("running"))));
  EXPECT_TRUE(engine.edit(alone(fixed("failure"))));
  broken = true;
  engine.set_fallback(last_resort);
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_FALSE(engine.active());

  EXPECT_TRUE(engine.start(alone(fixed("failure"))));
  EXPECT_THROW(start(fixed("failure")), std::runtime_error);
  EXPECT_EQ(tick(), Status::Failure);
  broken = false;
  start(fixed("failure"));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(engine.mission().phase, Phase::Recovery);
}

TEST_F(EngineTest, NoFallbackFollowsASuccessAStopOrAFailedFallback) {
  engine.set_fallback(compiled(fixed("failure")));
  start(fixed("success"));
  EXPECT_EQ(tick(), Status::Success);
  EXPECT_EQ(tick(), std::nullopt);
  start(go_to(5));
  tick();
  engine.stop();
  EXPECT_EQ(tick(), std::nullopt);
  EXPECT_EQ(platform.speed, std::nullopt);
  start(fixed("failure"));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(tick(), std::nullopt);
  EXPECT_EQ(seen<PhaseChanged>().size(), 7);
}

TEST_F(EngineTest, AFailedMissionNamesTheLowestNodeThatFailed) {
  const auto why = [this](NodeDef root) {
    events.clear();
    start(std::move(root));
    EXPECT_EQ(run(), Status::Failure);
    const Fault error = seen<PhaseChanged>().back().error.value_or(Fault{});
    return std::to_string(error.node.value_or(99)) + " " + error.what;
  };
  const NodeDef fails = fixed("failure");
  EXPECT_EQ(why(fails), "0 ");
  EXPECT_EQ(why(node("Sequence", {}, {fixed("success"), node("Sequence", {}, {fails})})), "3 ");
  EXPECT_EQ(why(node("Fallback", {}, {fails, fails})), "2 ");
  EXPECT_EQ(why(node("Parallel", {{"successes", std::int64_t{1}}},
                     {node("Sequence", {}, {go_to(0.3), fails}), fails})),
            "3 ");
  EXPECT_EQ(why(node("Sequence", {}, {fixed("success"), fixed("throw")})), "2 boom; fixed stopped");
  EXPECT_EQ(why(node("Clumsy", {{"runs", false}, {"breaks", true}})),
            "0 the real reason; dropped it");
  EXPECT_EQ(
      why(node("Sequence", {}, {fixed("success"), node("Frame", {{"throws", true}}, {fails})})),
      "2 boom; frame stopped");

  start(go_to(0.1));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_FALSE(seen<PhaseChanged>().back().error);

  engine.set_fallback(compiled(node("Clumsy", {{"runs", false}, {"breaks", true}})));
  events.clear();
  start(fixed("throw"));
  EXPECT_EQ(tick(), Status::Failure);
  const std::vector<PhaseChanged> changes = seen<PhaseChanged>();
  ASSERT_EQ(changes.size(), 3);
  EXPECT_EQ(changes[1].error.value_or(Fault{}).what, "boom; fixed stopped");
  EXPECT_EQ(changes[2].error.value_or(Fault{}).what, "the real reason; dropped it");
}

TEST_F(EngineTest, AMissionThatSucceedsGivesItsOutputs) {
  const auto giving = [](NodeDef last) {
    return TreeDef{.name = "test",
                   .keys = {{"#there", Type::Bool}, {"#never", Type::Bool}},
                   .root = node("Sequence", {},
                                {node("GoTo", {{"target", 0.2}, {"arrived", Ref{"#there"}}}),
                                 std::move(last)}),
                   .interface = {out("there", Type::Bool, "", Ref{"#there"}),
                                 out("never", Type::Bool, "", Ref{"#never"})}};
  };
  const auto fly = [&](NodeDef last) {
    engine.start(compile(giving(std::move(last)), registry).value());
    run();
    return seen<PhaseChanged>().back();
  };
  const PhaseChanged done = fly(fixed("success"));
  EXPECT_EQ(done.cause, Cause::Completed);
  EXPECT_EQ(done.outputs.size(), 1);
  EXPECT_TRUE(done.outputs.at("there") == Value{true});
  EXPECT_TRUE(fly(fixed("failure")).outputs.empty());

  engine.set_fallback(compile(giving(fixed("success")), registry).value());
  const PhaseChanged fallback = fly(fixed("failure"));
  EXPECT_EQ(fallback.from, Phase::Recovery);
  EXPECT_EQ(fallback.cause, Cause::Completed);
  EXPECT_TRUE(fallback.outputs.empty());
}

TEST_F(EngineTest, AMissionPastItsTimeLimitIsStoppedAndHasFailed) {
  engine.set_time_limit(1);
  engine.set_fallback(compiled(go_to(-5)));
  start(go_to(5));
  EXPECT_EQ(run(), Status::Failure);
  EXPECT_NEAR(platform.pos, 1.1, 0.15);
  EXPECT_TRUE(faulted("time limit"));
  const Fault error = seen<PhaseChanged>().back().error.value_or(Fault{.node = 99, .what = {}});
  EXPECT_FALSE(error.node);
  EXPECT_EQ(error.what, "the mission ran past its time limit");
  EXPECT_TRUE(faulted("stop 2"));
  EXPECT_EQ(run(30), Status::Running);
  EXPECT_LT(platform.pos, -1);
}

TEST_F(EngineTest, ALiveEditKeepsTheStateOfEveryNodeItDoesNotTouch) {
  EXPECT_FALSE(engine.edit(compiled(legs({1, 3}))));
  start(legs({1, 3}));
  tick();
  tick();
  events.clear();
  EXPECT_TRUE(engine.edit(compiled(legs({1, 2}))));
  tick();
  EXPECT_EQ(seen<Edited>().size(), 1);
  EXPECT_TRUE(seen<StatusChanged>().empty());
  EXPECT_FALSE(faulted("stop"));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_NEAR(platform.pos, 2, 0.15);
  EXPECT_FALSE(faulted("stop 3"));

  start(legs({5, 7}));
  tick();
  events.clear();
  EXPECT_TRUE(engine.edit(compiled(legs({1, 7}))));
  tick();
  EXPECT_TRUE(faulted("stop 3"));
  ASSERT_EQ(seen<StatusChanged>().size(), 2);
  EXPECT_EQ(seen<StatusChanged>().front().node, 1);
  EXPECT_EQ(seen<StatusChanged>().front().status, std::nullopt);
  EXPECT_TRUE(std::holds_alternative<KeyCleared>(events.at(2)));
  EXPECT_TRUE(std::holds_alternative<Edited>(events.at(3)));
  EXPECT_EQ(platform.speed, -1.0);
  EXPECT_FALSE(engine.edit(compiled(legs({9}), {{"flag", Type::Bool}})));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_NEAR(platform.pos, 7, 0.15);
}

TEST_F(EngineTest, AChildAddedBehindTheRunningOneLeavesItsParentWhereItIs) {
  start(legs({1, 2}));
  while (platform.pos < 1.5) {
    tick();
  }
  events.clear();
  EXPECT_TRUE(engine.edit(compiled(legs({1, 2, 3}))));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_FALSE(faulted("stop 3"));
  EXPECT_NEAR(platform.pos, 3, 0.15);

  start(legs({4, 5}));
  while (platform.pos < 4.5) {
    tick();
  }
  NodeDef detour = legs({4, 5});
  detour.children.insert(detour.children.begin(), named(9, go_to(3.5)));
  EXPECT_TRUE(engine.edit(compiled(detour)));
  tick();
  EXPECT_TRUE(faulted("stop 1"));
  EXPECT_EQ(platform.speed, -1.0);
  EXPECT_EQ(run(), Status::Success);
  EXPECT_NEAR(platform.pos, 5, 0.15);

  NodeDef both = legs({9}, "Parallel");
  both.children.push_back(named(7, node("Sequence", {}, {named(8, fixed("running"))})));
  start(both);
  tick();
  events.clear();
  EXPECT_TRUE(engine.edit(compiled(legs({9}, "Parallel"))));
  tick();
  EXPECT_TRUE(faulted("fixed stopped"));
  EXPECT_FALSE(faulted("stop 3"));
  EXPECT_EQ(platform.speed, 1.0);

  both = legs({9}, "Parallel");
  both.children.push_back(named(3, fixed("success")));
  start(both);
  tick();
  both.children.back() = named(3, fixed("running"));
  EXPECT_TRUE(engine.edit(compiled(both)));
  both.children.back() = named(8, fixed("failure"));
  EXPECT_TRUE(engine.edit(compiled(both)));
  EXPECT_EQ(run(), Status::Failure);
}

TEST_F(EngineTest, ALiveEditKeepsWhatHasFinishedAndTheStateOfAnActionItStartsAgain) {
  const auto survey = [](double leg, int lines) {
    return named(
        1, node("Sequence", {},
                {named(2, go_to(leg)), named(3, node("Lines", {{"lines", std::int64_t{lines}}}))}));
  };
  start(survey(0, 9));
  tick();
  tick();
  events.clear();
  EXPECT_TRUE(engine.edit(compiled(survey(7, 9))));
  EXPECT_TRUE(engine.edit(compiled(survey(7, 4))));
  EXPECT_EQ(run(), Status::Success);
  EXPECT_EQ(faults(), (std::vector<std::string>{"2 start", "2 line 3", "2 line 4"}));
  EXPECT_NEAR(platform.pos, 0, 0.01);
}

TEST_F(EngineTest, ALiveEditMakesANodeOfAnotherTypeAnewUnderTheSameId) {
  start(named(1, node("Sequence", {}, {named(2, go_to(5))})));
  tick();
  EXPECT_TRUE(engine.edit(compiled(named(1, node("Sequence", {}, {named(2, node("Raise"))})))));
  EXPECT_EQ(tick(), Status::Success);
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 stop 3", "1 raised"}));
}

struct ResumeTest : EngineTest {
  void resume(const NodeDef& root, std::map<std::string, Type, std::less<>> keys = {}) {
    const Progress left = engine.progress();
    events.clear();
    EXPECT_TRUE(second.resume(compiled(root, std::move(keys)), left, 1));
    EXPECT_EQ(second.progress(), left);
  }
  std::optional<Status> run_second(int limit = 100) {
    std::optional<Status> result = Status::Running;
    for (; limit > 0 && result == Status::Running; --limit) {
      result = second.tick(clock += FakeIo::kPeriod);
    }
    return result;
  }
  static NodeDef guarded() {
    return node(
        "Sequence", {{"memory", false}},
        {node("Sees", {{"pos", Ref{"example.pos"}}}),
         node("Sequence", {},
              {node("Raise", {{"flag", Ref{"up"}}}),
               node("Parallel", {}, {node("Raise"), node("Lines", {{"lines", std::int64_t{9}}})}),
               node("IsTrue", {{"flag", Ref{"up"}}})})});
  }

  std::map<std::string, Type, std::less<>> up = {{"up", Type::Bool}};
  Engine second{registry, [this](double /*now*/, const std::vector<Event>& batch) {
                  events.insert(events.end(), batch.begin(), batch.end());
                }};
  double clock = 0;
};

TEST_F(ResumeTest, AFailedMissionGoesOnWithNewNodesAndRepeatsNothingThatHadFinished) {
  engine.set_fallback(compiled(fixed("running")));
  start(guarded(), up);
  run(2);
  platform.silent = true;
  EXPECT_EQ(run(), Status::Failure);
  EXPECT_EQ(faults(), (std::vector<std::string>{"3 raised", "5 raised", "6 start", "6 line 1",
                                                "6 line 2", "6 line 3", "6 line 4", "6 line 5"}));
  tick();
  platform.silent = false;
  resume(guarded(), up);
  EXPECT_EQ(run_second(), Status::Success);
  EXPECT_EQ(faults(),
            (std::vector<std::string>{"6 start", "6 line 6", "6 line 7", "6 line 8", "6 line 9"}));
  const auto statuses = seen<StatusChanged>();
  ASSERT_GE(statuses.size(), 2);
  EXPECT_EQ(statuses.at(0).node, 3);
  EXPECT_EQ(statuses.at(0).status, Status::Success);
  EXPECT_EQ(statuses.at(1).node, 5);
  EXPECT_TRUE(second.progress().nodes.empty());
}

TEST_F(ResumeTest, ASequenceThatRepeatsOnResumeRunsItsFinishedStepsAndKeepsTheInterruptedOne) {
  const NodeDef root = node("Sequence", {{"repeat_on_resume", true}},
                            {lines(2), node("Sequence", {}, {node("Raise"), lines(9)})});
  start(root);
  run(4);
  resume(root);
  EXPECT_EQ(run_second(3), Status::Running);
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 start", "1 line 1", "1 line 2", "4 start",
                                                "4 line 4", "4 line 5"}));
}

TEST_F(ResumeTest, AMissionThatFailsAgainBeforeItReachesItsPlaceStillHasIt) {
  start(guarded(), up);
  run(3);
  platform.silent = true;
  EXPECT_EQ(run(), Status::Failure);
  const Progress left = engine.progress();
  start(guarded(), up);
  engine.stop();
  EXPECT_TRUE(engine.progress().nodes.empty());
  EXPECT_TRUE(engine.resume(compiled(guarded(), up), left, 1));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(engine.progress(), left);
}

TEST_F(ResumeTest, AFallbackThatFailedStartsAllButItsLastChildAfresh) {
  for (const std::int64_t ticks : {1, 2}) {
    const NodeDef root =
        node("Fallback", {},
             {node("Sequence", {}, {node("Raise"), node("Count")}),
              node("Sequence", {}, {node("Lines", {{"lines", ticks}}), node("Count")})});
    start(root);
    EXPECT_EQ(run(), Status::Failure);
    resume(root);
    EXPECT_EQ(run_second(), Status::Failure);
    EXPECT_EQ(faults(), (std::vector<std::string>{"2 raised", "3 tick 1", "6 tick 1"})) << ticks;
  }
}

TEST_F(ResumeTest, AParallelCountsTheChildrenThatHadEndedBeforeTheInterruption) {
  const NodeDef root = node("Parallel", {{"successes", std::int64_t{2}}},
                            {node("Count"), node("Raise"), lines(4), lines(9)});
  start(root);
  run(2);
  resume(root);
  EXPECT_EQ(run_second(), Status::Success);
  EXPECT_EQ(faults(),
            (std::vector<std::string>{"3 start", "3 line 3", "4 start", "4 line 3", "3 line 4"}));
}

TEST_F(ResumeTest, AParallelWithoutMemoryAsksAFinishedChildAgain) {
  const NodeDef root = node("Parallel", {{"memory", false}}, {node("Raise"), lines(9)});
  start(root);
  run(2);
  resume(root);
  EXPECT_EQ(run_second(1), Status::Running);
  EXPECT_EQ(faults(), (std::vector<std::string>{"1 raised", "2 start", "2 line 3"}));
}

TEST_F(ResumeTest, AParallelThatFailedTriesItsFailedChildrenAgainAndKeepsTheRest) {
  const NodeDef root = node(
      "Parallel", {{"successes", std::int64_t{3}}},
      {node("Raise"), node("Count"), lines(9), node("Sequence", {}, {lines(2), node("Count")})});
  start(root);
  EXPECT_EQ(run(), Status::Failure);
  resume(root);
  EXPECT_EQ(run_second(), Status::Failure);
  EXPECT_EQ(faults(), (std::vector<std::string>{"2 tick 1", "3 start", "3 line 3", "6 tick 1"}));
}

TEST_F(ResumeTest, ARestoredChildThatIsPassedOverStartsAfreshInTheNextRunOfItsParent) {
  const NodeDef root = node("Twice", {},
                            {node("Fallback", {{"memory", false}},
                                  {node("Once"), node("Lines", {{"lines", std::int64_t{9}}})})});
  start(root);
  run(3);
  resume(root);
  EXPECT_EQ(run_second(1), Status::Running);
  EXPECT_EQ(faults(), (std::vector<std::string>{"3 start", "3 line 1"}));
}

TEST_F(ResumeTest, AMissionPastItsTimeLimitKeepsItsPlace) {
  engine.set_time_limit(0.25);
  const NodeDef root = node("Lines", {{"lines", std::int64_t{9}}});
  start(root);
  EXPECT_EQ(run(), Status::Failure);
  resume(root);
  EXPECT_EQ(run_second(1), Status::Running);
  EXPECT_EQ(faults(), (std::vector<std::string>{"0 start", "0 line 4"}));
}

TEST_F(ResumeTest, RefusesTheProgressOfAnotherTreeAndFliesNothing) {
  start(guarded(), up);
  tick();
  Progress left = engine.progress();
  EXPECT_THROW(second.resume(compiled(fixed("success")), left, 1), std::invalid_argument);
  left.nodes.back().states.emplace_back(1.0);
  EXPECT_THROW(second.resume(compiled(guarded(), up), left, 1), std::invalid_argument);
  left = engine.progress();
  left.nodes.at(6).states.at(0) = Value{"two"};
  EXPECT_THROW(second.resume(compiled(guarded(), up), left, 1), std::invalid_argument);
  left = engine.progress();
  left.keys["up"] = Value{"yes"};
  EXPECT_THROW(second.resume(compiled(guarded(), up), left, 1), std::invalid_argument);
  EXPECT_FALSE(second.active());
  EXPECT_TRUE(second.resume(compiled(guarded(), up), engine.progress(), 1));
}

TEST_F(ResumeTest, GoesOnWithoutAKeyThatWentWithANodeThatAnEditRemoved) {
  start(guarded(), up);
  tick();
  Progress left = engine.progress();
  left.keys["Note#7.text"] = Value{"gone"};
  EXPECT_TRUE(second.resume(compiled(guarded(), up), left, 1));
  EXPECT_EQ(second.progress(), engine.progress());
}

TEST_F(ResumeTest, SaysThatARestartBroughtTheMissionBackAndHowManyInARow) {
  start(lines(9));
  tick();
  const Progress left = engine.progress();
  events.clear();
  EXPECT_TRUE(second.resume(compiled(lines(9)), left, 2));
  EXPECT_EQ(second.mission().phase, Phase::Mission);
  EXPECT_EQ(second.mission().restarts, 2);
  second.tick(clock);
  EXPECT_EQ(seen<PhaseChanged>().at(0).cause, Cause::Restart);
  EXPECT_FALSE(second.resume(compiled(lines(9)), left, 2)) << "while a mission flies";
}

TEST_F(ResumeTest, TheFallbackTreeAfterAResumedMissionHasRestartsOfItsOwn) {
  start(fixed("failure"));
  const Progress left = engine.progress();
  second.set_fallback(compiled(fixed("running")));
  EXPECT_TRUE(second.resume(compiled(fixed("failure")), left, 3));
  second.tick(clock);
  EXPECT_EQ(second.mission().phase, Phase::Recovery);
  EXPECT_EQ(second.mission().restarts, 0);
}

TEST_F(ResumeTest, WaitsForTheTelemetryItNeedsTenSecondsAtMost) {
  start(go_to(5));
  const Progress left = engine.progress();
  for (const bool comes : {true, false}) {
    engine.stop();
    tick();
    platform.silent = true;
    events.clear();
    Engine later{registry, keep};
    EXPECT_TRUE(later.resume(compiled(go_to(5)), left, 1));
    EXPECT_EQ(later.telemetry_waited_for(), std::vector<std::string>{"example.pos"});
    EXPECT_EQ(later.tick(100), std::nullopt);
    EXPECT_EQ(later.tick(109.9), std::nullopt);
    EXPECT_EQ(visits(), Visits{});
    EXPECT_TRUE(later.active());
    if (comes) {
      platform.ingest->push("example.pos", 0.0);
    }
    EXPECT_EQ(later.tick(comes ? 109.95 : 110), comes ? Status::Running : Status::Failure);
    EXPECT_TRUE(later.telemetry_waited_for().empty());
    EXPECT_NE(comes, faulted("the tree starts without a value of 'example.pos'"));
  }
}

TEST_F(ResumeTest, AStopEndsTheWaitForTelemetry) {
  platform.silent = true;
  Engine later{registry};
  later.set_fallback(compiled(go_to(5)));
  EXPECT_TRUE(later.fall_back({.phase = Phase::Mission, .name = "x"}, "killed"));
  EXPECT_EQ(later.tick(100), std::nullopt);
  EXPECT_TRUE(later.waits_for_telemetry());
  later.stop();
  EXPECT_FALSE(later.waits_for_telemetry());
}

TEST_F(ResumeTest, TelemetryThatArrivesDuringATickEndsTheWaitAtTheNext) {
  add_team(registry);
  platform.silent = true;
  Engine later{registry};
  bool arrives = false;
  later.set_team([&] {
    if (arrives) {
      platform.ingest->push("example.pos", 0.0);
    }
    return std::vector<team::Peer>{};
  });
  later.set_fallback(compiled(go_to(5)));
  EXPECT_TRUE(later.fall_back({.phase = Phase::Mission, .name = "x"}, "killed"));
  EXPECT_EQ(later.tick(100), std::nullopt);
  arrives = true;
  EXPECT_EQ(later.tick(100.1), std::nullopt);
  EXPECT_EQ(later.tick(100.2), Status::Running);
}

TEST_F(EngineTest, EachRunOfANodeStartsWithItsStateAsDeclared) {
  start(node("Parallel", {},
             {fixed("running"),
              node("Fallback", {{"memory", false}},
                   {node("Sequence", {{"memory", false}},
                         {node("Sees", {{"pos", Ref{"example.pos"}}}), fixed("running")}),
                    node("Lines", {{"lines", std::int64_t{9}}})})}));
  events.clear();
  platform.silent = true;
  for (int limit = 20; limit > 0 && !faulted("line 2"); --limit) {
    tick();
  }
  platform.ingest->push("example.pos", 0.0);
  tick();
  events.clear();
  for (int limit = 20; limit > 0 && !faulted("line"); --limit) {
    tick();
  }
  EXPECT_TRUE(faulted("line 1"));
}

TEST_F(EngineTest, AStateThatNoValueCanHoldIsAFaultWhenItIsSaved) {
  start(node("Unsaved"));
  tick();
  const Progress left = engine.progress();
  EXPECT_EQ(left.nodes.at(0).states, List{std::int64_t{7}});
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_TRUE(faulted("a State cannot be saved: holds an int too large"));
  events.clear();
  engine.progress();
  tick();
  EXPECT_FALSE(faulted("a State cannot be saved")) << "once is enough";
}

TEST_F(EngineTest, TextThatIsNotUtf8IsAFaultWhenItIsSaved) {
  start(node("Bytes", {{"out", Ref{"note"}}, {"copy", Ref{"copy"}}}),
        {{"note", Type::String}, {"copy", Type::String}});
  tick();
  EXPECT_EQ(engine.progress().nodes.at(0).states, (List{Value{List{"text", Bytes::kTexts[0]}}}));
  EXPECT_EQ(engine.progress().keys.at("note"), Value{Bytes::kTexts[0]});
  tick();
  for (int looks = 0; looks < 2; ++looks) {
    const Progress left = engine.progress();
    EXPECT_EQ(left.nodes.at(0).states, List{Value{List{"none"}}});
    EXPECT_TRUE(left.keys.empty());
    tick();
  }
  EXPECT_TRUE(faulted("a State cannot be saved: it holds text that is not UTF-8"));
  EXPECT_TRUE(faulted("key 'note' cannot be saved: it holds text that is not UTF-8"));
  EXPECT_TRUE(faulted("key 'copy' cannot be saved: it holds text that is not UTF-8"));
  EXPECT_EQ(faults().size(), 3) << "once is enough";
}

TEST_F(EngineTest, CompilerRefusesAnIdUsedTwiceAndATreeTooDeep) {
  const auto twice =
      compile({.name = "twice", .keys = {}, .root = legs({1, 2, 3}, "Missing")}, registry);
  EXPECT_TRUE(testing::PrintToString(twice.error()).contains("node 1 (Missing)"));
  NodeDef same = legs({1, 2});
  same.children.back().id = 2;
  const auto tree = compile({.name = "same", .keys = {}, .root = same}, registry);
  ASSERT_FALSE(tree.has_value());
  EXPECT_TRUE(tree.error().front().contains("node 2 (GoTo): its id is used twice"));
  NodeDef deep = go_to(1);
  for (std::size_t level = 0; level < kMaxDepth; ++level) {
    deep = node("Sequence", {}, {deep});
  }
  const auto tall = compile({.name = "deep", .keys = {}, .root = deep}, registry);
  ASSERT_FALSE(tall.has_value());
  EXPECT_EQ(tall.error().size(), 1);
}

struct PeersTest : EngineTest {
  PeersTest() {
    engine.set_peers([this](const PeerKey& wanted) {
      asked.push_back(wanted.name());
      return wanted.role == "scout" ? scouts : tenders;
    });
  }
  [[nodiscard]] double seconds_before_the_next_tick(double age) const {
    return now + FakeIo::kPeriod - age;
  }
  [[nodiscard]] PeerValue at(double pos, double age, std::uint8_t robot = 7) const {
    static std::uint64_t arrival = 0;
    return {.source = Id{.bytes = {robot}},
            .arrival = ++arrival,
            .value = std::make_shared<const Stored>(Value{pos}),
            .written = seconds_before_the_next_tick(age)};
  }
  static NodeDef chase(const std::string& role = "scout") {
    return named(2, node("GoTo", {{"target", Ref{"peer." + role + ".example.shared"}}}));
  }
  static NodeDef again_and_again(NodeDef child) {
    return node("Parallel", {{"successes", std::int64_t{2}}, {"memory", false}},
                {std::move(child), fixed("running"), fixed("running")});
  }
  static NodeDef report(const std::string& role = "scout") {
    return node("Report", {{"pos", Ref{"peer." + role + ".example.shared"}}});
  }
  static NodeDef watch() { return node("Sees", {{"pos", Ref{"peer.scout.example.shared"}}}); }
  [[nodiscard]] std::string refusal(NodeDef root) const {
    const auto tree = compile({.name = "test", .keys = {}, .root = std::move(root)}, registry);
    return tree ? "" : tree.error().front();
  }
  std::vector<PeerValue> scouts;
  std::vector<PeerValue> tenders;
  std::vector<std::string> asked;
};

TEST_F(PeersTest, APortReadsTheNewestValueOfTheRobotsWithARole) {
  scouts = {at(-5, 0.2, 7), at(5, 0.1, 8), at(-5, 0.15, 9)};
  start(chase());
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, 1);
  EXPECT_EQ(asked, std::vector<std::string>{"peer.scout.example.shared"});
  scouts[0] = at(-5, 0, 7);
  tick();
  EXPECT_EQ(platform.speed, -1);
  EXPECT_TRUE(faults().empty());
}

TEST_F(PeersTest, AValueIsGoodForTheMaxAgeOfItsKeyOnOtherRobotsAndThenReadsAsNothing) {
  now = 100;
  scouts = {at(5, 0.2)};
  start(report());
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(faults(), std::vector<std::string>{"0 5 from tick 2, 0.20 s old"});
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(
      faults().back(),
      "0 input port 'pos' has no value: key 'peer.scout.example.shared' was written 0.30 s ago "
      "and is good for 0.25 s");
}

TEST_F(PeersTest, OneReportIsNewOnceAlsoWhenItsRobotDropsTheRoleInBetween) {
  start(again_and_again(report()));
  tick();
  const PeerValue seven = at(5, 0);
  scouts = {seven};
  tick();
  EXPECT_EQ(faults().back(), "1 5 from tick 3, 0.00 s old");
  scouts.clear();
  tick();
  scouts = {seven};
  tick();
  EXPECT_EQ(faults().back(), "1 5 from tick 3, 0.20 s old");
  scouts = {at(5, 0, 8)};
  tick();
  EXPECT_EQ(faults().back(), "1 5 from tick 6, 0.00 s old");
}

TEST_F(PeersTest, AStopCutShortForWantOfAPeerIsAFault) {
  scouts = {at(5, 0)};
  start(node("Sequence", {{"memory", false}},
             {node("Once"), node("ReadsAsItStops", {{"pos", Ref{"peer.scout.example.shared"}}})}));
  EXPECT_EQ(tick(), Status::Running);
  scouts.clear();
  events.clear();
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{"2 input port 'pos' has no value: key "
                                               "'peer.scout.example.shared' was never written"});
}

TEST_F(PeersTest, AFallbackTreeReadsAPeersKey) {
  scouts = {at(5, 0)};
  engine.set_fallback(compiled(report()));
  start(fixed("failure"));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{"0 5 from tick 2, 0.00 s old"});
}

TEST_F(PeersTest, TheKeysReadOfPeersAreThoseOfTheMissionAndOfTheFallbackTreeThatMayFollow) {
  using Keys = std::set<std::string>;
  const Keys shared{"example.shared"};
  EXPECT_EQ(engine.keys_read_of_peers(), Keys{});
  start(again_and_again(watch()));
  EXPECT_EQ(engine.keys_read_of_peers(), shared);
  start(fixed("running"));
  EXPECT_EQ(engine.keys_read_of_peers(), Keys{});
  engine.set_fallback(compiled(again_and_again(watch())));
  EXPECT_EQ(engine.keys_read_of_peers(), shared);
  start(fixed("failure"));
  tick();
  EXPECT_EQ(engine.mission().phase, Phase::Recovery);
  EXPECT_EQ(engine.keys_read_of_peers(), shared);
  engine.stop();
  EXPECT_EQ(engine.keys_read_of_peers(), Keys{});
}

TEST_F(PeersTest, AMissionThatFailsForWantOfAPeerSaysSoOnce) {
  start(node("Fallback", {}, {report("skout"), report("tender")}));
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{
                          "2 heard no 'example.shared' from a robot with the role 'tender'"});
}

TEST_F(PeersTest, AMissionThatFailsLaterForAnotherReasonSaysNothingOfAPeer) {
  start(node("Fallback", {},
             {report(), node("Sequence", {{"memory", false}}, {node("Once"), fixed("running")})}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(tick(), Status::Failure);
  EXPECT_EQ(faults(), std::vector<std::string>{"4 fixed stopped"});
}

TEST_F(PeersTest, AValueIsGoneWithTheRoleOfItsRobot) {
  scouts = {at(5, 0)};
  start(again_and_again(watch()));
  const auto last = [this] {
    std::optional<Status> status;
    for (const StatusChanged& changed : seen<StatusChanged>()) {
      status = changed.node == 1 ? changed.status : status;
    }
    return status;
  };
  tick();
  EXPECT_EQ(last(), Status::Success);
  scouts.clear();
  tick();
  EXPECT_EQ(last(), Status::Failure);
}

TEST_F(PeersTest, ARobotOutOfReachFailsTheNodeThatNeedsItWithoutAFault) {
  start(node("Fallback", {{"memory", false}}, {chase(), named(3, go_to(-5))}));
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, -1);
  scouts = {at(5, 0)};
  tick();
  EXPECT_EQ(platform.speed, 1);
  scouts[0].written = seconds_before_the_next_tick(1);
  tick();
  EXPECT_EQ(platform.speed, -1);
  EXPECT_TRUE(std::ranges::all_of(faults(), [](const std::string& fault) {
    return fault.contains(" stop ");
  })) << testing::PrintToString(faults());
}

TEST_F(PeersTest, AValueIsNewOnce) {
  scouts = {at(5, 0)};
  start(chase());
  tick();
  tick();
  const auto from_peers = [this] {
    return std::ranges::count(seen<KeyWritten>(), "peer.scout.example.shared", &KeyWritten::key);
  };
  EXPECT_EQ(from_peers(), 1);
  scouts = {at(5, 0)};
  tick();
  EXPECT_EQ(from_peers(), 2);
}

TEST_F(PeersTest, ALiveEditToAnotherRoleStartsTheActionAgain) {
  scouts = {at(5, 0)};
  start(named(1, node("Fallback", {}, {chase()})));
  tick();
  ASSERT_TRUE(engine.edit(compiled(named(1, node("Fallback", {}, {chase()})))));
  EXPECT_TRUE(faults().empty());
  ASSERT_TRUE(engine.edit(compiled(named(1, node("Fallback", {}, {chase("tender")})))));
  tenders = {at(-5, 0)};
  EXPECT_EQ(tick(), Status::Running);
  EXPECT_EQ(platform.speed, -1);
  EXPECT_EQ(faults(), std::vector<std::string>{
                          "1 stop " + std::to_string(std::to_underlying(StopReason::Edited))});
}

TEST_F(PeersTest, ASubtreeReadsAPeersKey) {
  const Library library{
      {"follow", {.name = "follow", .keys = {}, .root = node("Sequence", {}, {chase()})}}};
  const auto whole =
      expand({.name = "test", .keys = {}, .root = node("follow")}, library, registry);
  ASSERT_TRUE(whole.has_value()) << whole.error().front();
  EXPECT_TRUE(compile(*whole, registry).has_value());
}

TEST_F(PeersTest, TheCompilerRefusesWhatNoRobotCouldGive) {
  const auto target = [](const std::string& key) { return node("GoTo", {{"target", Ref{key}}}); };
  EXPECT_EQ(refusal(target("peer.scout.example.shared")), "");
  EXPECT_TRUE(
      refusal(target("peer.scout.example.pos"))
          .ends_with("needs key 'example.pos' of another robot, which is not shared: its Io has "
                     "to mark it"));
  EXPECT_TRUE(refusal(target("peer.scout.nowhere"))
                  .ends_with("needs key 'nowhere' of another robot, which nothing declares here"));
  EXPECT_TRUE(refusal(target("peer.a scout.example.shared")).contains("which nothing declares"));
  EXPECT_TRUE(refusal(node("IsTrue", {{"flag", Ref{"peer.scout.example.shared"}}}))
                  .contains("is a bool but key 'peer.scout.example.shared' is a float"));
  EXPECT_TRUE(refusal(node("GoTo", {{"target", 1.0}, {"speed", Ref{"peer.scout.example.shared"}}}))
                  .contains("cannot write 'example.shared' of another robot"));
}

TEST(EngineSettings, EachIoIsMadeWithTheSettingsFiledUnderItsName) {
  std::map<std::string, Settings, std::less<>> made;
  Registry registry;
  for (const std::string name : {"left", "right"}) {
    registry.add(IoManifest{.name = name,
                            .description = "",
                            .telemetry = {},
                            .commands = {},
                            .make = [&made, name](Ingest& /*ingest*/, const Settings& settings) {
                              made[name] = settings;
                              return std::make_unique<Io>();
                            }});
  }
  const Engine engine{registry, {}, {{"left", {{"gain", 2.0}}}}};
  EXPECT_EQ(made.at("left"), (Settings{{"gain", 2.0}}));
  EXPECT_TRUE(made.at("right").empty());
  EXPECT_THROW((Engine{registry, {}, {{"lefft", {}}}}), std::invalid_argument);
}

class Beacon : public Io {
 public:
  explicit Beacon(Ingest& ingest)
      : thread_{[&ingest](const std::stop_token& stop) {
          for (double pos = 0; !stop.stop_requested(); pos += 1) {
            ingest.push("example.pos", pos);
          }
        }} {}

 private:
  std::jthread thread_;
};

TEST(EngineThreads, LatchesTelemetryPushedFromAnotherThread) {
  Registry registry;
  registry.add(IoManifest{.name = "beacon",
                          .description = "",
                          .telemetry = {telemetry("example.pos", Type::Float, "metres")},
                          .commands = {},
                          .make = [](Ingest& ingest, const Settings& /*settings*/) {
                            return std::make_unique<Beacon>(ingest);
                          }});
  std::vector<double> latched;
  int faults = 0;
  Engine engine{registry, [&latched, &faults](double /*now*/, const std::vector<Event>& events) {
                  for (const Event& event : events) {
                    if (const auto* written = std::get_if<KeyWritten>(&event)) {
                      latched.push_back(written->value->as<double>());
                    }
                    faults += std::holds_alternative<Fault>(event) ? 1 : 0;
                  }
                }};
  for (int tick = 1; tick <= 200; ++tick) {
    engine.tick(tick * 0.1);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  EXPECT_EQ(faults, 0);
  EXPECT_GT(latched.size(), 1);
  EXPECT_TRUE(std::ranges::is_sorted(latched));
}
TEST(Engine, ACheckOnAnOptionalPortIsNotAskedOfNothing) {
  struct Cap : Condition {
    static std::string_view positive(const Value& value) {
      return std::get<double>(value) > 0 ? "" : "above zero";
    }
    In<std::optional<double>> limit{this, "limit", "", positive};
    bool evaluate(TickContext& ctx) override { return !limit(ctx).has_value(); }
  };
  struct Clear : Condition {
    Out<std::optional<double>> cap{this, "cap", ""};
    bool evaluate(TickContext& ctx) override {
      cap.set(ctx, std::nullopt);
      return true;
    }
  };
  Registry registry;
  add_composites(registry);
  registry.add<Cap>("Cap", "");
  registry.add<Clear>("Clear", "");
  for (const Binding& limit : {Binding{Value{}}, Binding{Ref{"cap"}}}) {
    auto tree = compile(
        {.name = "test",
         .keys = {{"cap", type_of<std::optional<double>>()}},
         .root = {.type = "Sequence",
                  .ports = {},
                  .children = {{.type = "Clear", .ports = {{"cap", Ref{"cap"}}}, .children = {}},
                               {.type = "Cap", .ports = {{"limit", limit}}, .children = {}}}}},
        registry);
    ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
    Engine engine{registry};
    engine.start(std::move(tree).value());
    EXPECT_EQ(engine.tick(1), Status::Success);
  }
}

TEST(Engine, AMissionReadsTheListOfItsTeamWhichIsEmptyWithoutLinks) {
  struct CountPeers : Action {
    In<std::vector<team::Peer>> peers{this, "peers", "", Ref{"team.peers"}};
    Status on_tick(TickContext& ctx) override {
      std::string names;
      for (const team::Peer& peer : peers(ctx)) {
        names += peer.name + " ";
      }
      ctx.fault(std::format("{}{:.1f} s old", names, peers.sample(ctx).age));
      return Status::Running;
    }
  };
  Registry registry;
  add_team(registry);
  registry.add<CountPeers>("CountPeers", "");
  EXPECT_EQ(unprovided(registry), std::vector<std::string>{});
  EXPECT_TRUE(registry.types().contains("team.Peer"));
  std::vector<std::string> said;
  Engine engine{registry, [&said](double /*now*/, const std::vector<Event>& events) {
                  for (const Event& event : events) {
                    if (const auto* fault = std::get_if<Fault>(&event)) {
                      said.push_back(fault->what);
                    }
                  }
                }};
  auto tree = compile({.name = "test", .keys = {}, .root = node("CountPeers")}, registry);
  ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
  EXPECT_EQ(engine.required_telemetry_without_value(*tree), std::vector<std::string>{});
  engine.start(std::move(tree).value());
  engine.tick(1);
  engine.tick(11);
  std::vector<team::Peer> team(1);
  team[0].name = "auv2";
  engine.set_team([&team] { return team; });
  engine.tick(12);
  team.emplace_back().name = "auv3";
  engine.tick(13);
  EXPECT_EQ(said, (std::vector<std::string>{"0.0 s old", "0.0 s old", "auv2 0.0 s old",
                                            "auv2 auv3 0.0 s old"}));
}

TEST(Engine, RefusesANodeWhoseHandWrittenManifestIsNotItsClassAndStopsNothing) {
  struct Limit : Condition {
    In<double> limit{this, "limit", ""};
    In<bool> flag{this, "flag", ""};
    bool evaluate(TickContext& ctx) override { return flag(ctx) && limit(ctx) > 0; }
  };
  struct Forever : Action {
    Status on_tick(TickContext& /*ctx*/) override { return Status::Running; }
  };
  Registry registry;
  registry.add<Forever>("Forever", "");
  registry.add({.name = "Limit",
                .kind = Kind::Condition,
                .description = "",
                .ports = {in("flag", Type::Bool, ""), in("limit", Type::Float, "")},
                .make = make<Limit>});
  auto tree = compile(
      {.name = "test",
       .keys = {},
       .root = {.type = "Limit", .ports = {{"flag", true}, {"limit", 1.0}}, .children = {}}},
      registry);
  ASSERT_TRUE(tree.has_value());
  auto flying = compile(
      {.name = "flying", .keys = {}, .root = {.type = "Forever", .ports = {}, .children = {}}},
      registry);
  ASSERT_TRUE(flying.has_value());
  Engine engine{registry};
  engine.start(std::move(flying).value());
  EXPECT_EQ(engine.tick(1), Status::Running);
  try {
    engine.start(std::move(tree).value(), true);
    FAIL();
  } catch (const std::logic_error& error) {
    EXPECT_STREQ(error.what(),
                 "node type 'Limit': its manifest lists other ports than its class declares");
  }
  EXPECT_EQ(engine.tick(2), Status::Running);
}

#ifndef NDEBUG
TEST(Blackboard, InADebugBuildAValueIsLentFromANewPlaceEachTick) {
  Registry registry;
  registry.add(IoManifest{.name = "gauge",
                          .description = "",
                          .telemetry = {telemetry("example.level", Type::Float, "")},
                          .commands = {},
                          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Io>();
                          }});
  Blackboard board{registry};
  board.advance(1);
  board.write(0, 2.5);
  const Stored* lent = board.read(0).stored;
  EXPECT_EQ(board.read(0).stored, lent);
  board.advance(2);
  EXPECT_NE(board.read(0).stored, lent);
  EXPECT_EQ(board.read(0).stored->value(), Value{2.5});
}
#endif

TEST(Blackboard, ASlotRecordsTheSourceOfItsLastWrite) {
  Blackboard board{Registry{}};
  ASSERT_TRUE(board.open({{"speed", Type::Float}}));
  const std::size_t speed = 0;
  const Id peer{.bytes = {7}};
  board.write(speed, 1.0, peer);
  board.advance(1);
  EXPECT_EQ(board.slot(speed).source, peer);
  EXPECT_THROW(board.write(speed, "fast"), std::runtime_error);
  EXPECT_EQ(board.slot(speed).source, peer);
  board.write(speed, 2.0);
  EXPECT_EQ(board.slot(speed).source, std::nullopt);
}

TEST(Engine, ALentValueStaysAsItIsUntilTheTickEnds) {
  using survey::Route;
  struct Write : Action {
    In<Route> route{this, "route", ""};
    In<std::string> name{this, "name", ""};
    Out<Route> to{this, "to", "", Ref{"route"}};
    Out<Route> sent{this, "sent", "", Ref{"cmd.route"}};
    Out<std::string> label{this, "label", "", Ref{"name"}};
    Status on_tick(TickContext& ctx) override {
      to.set(ctx, route(ctx));
      label.set(ctx, name(ctx));
      sent.set(ctx, route(ctx));
      return Status::Success;
    }
  };
  struct Hold : Decorator {
    In<Route> route{this, "route", "", Ref{"route"}};
    In<Route> command{this, "command", "", Ref{"cmd.route"}};
    In<std::string> name{this, "name", "", Ref{"name"}};
    In<Route> literal{this, "literal", "", Route{.legs = {7}}};
    State<Route> kept{this};
    Status tick(TickContext& ctx) override {
      if (kept->legs.empty()) {
        *kept = route(ctx);
        return Status::Running;
      }
      const Route& held = route(ctx);
      const Route& commanded = command(ctx);
      const std::string& label = name(ctx);
      const Route& bound = literal(ctx);
      ctx.tick_child();
      EXPECT_EQ(held.legs, std::vector{1.0});
      EXPECT_EQ(commanded.legs, std::vector{1.0});
      EXPECT_EQ(label, "old");
      EXPECT_EQ(route(ctx).legs, std::vector{2.0});
      EXPECT_EQ(kept->legs, std::vector{1.0});
      EXPECT_EQ(command(ctx).legs, std::vector{2.0});
      EXPECT_EQ(name(ctx), "new");
      EXPECT_EQ(&literal(ctx), &bound);
      EXPECT_EQ(bound.legs, std::vector{7.0});
      return Status::Success;
    }
  };
  Registry registry;
  add_composites(registry);
  registry.add<Write>("Write", "");
  registry.add<Hold>("Hold", "");
  registry.add(IoManifest{.name = "helm",
                          .description = "",
                          .telemetry = {},
                          .commands = {command("cmd.route", type_of<Route>(), "", 1)},
                          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Io>();
                          }});
  const auto write = [](double leg, const char* name) {
    return node("Write", {{"route", Route{.legs = {leg}}}, {"name", name}});
  };
  auto tree = compile(
      {.name = "test",
       .keys = {{"route", type_of<Route>()}, {"name", Type::String}},
       .root = node("Sequence", {}, {write(1, "old"), node("Hold", {}, {write(2, "new")})})},
      registry);
  ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
  std::vector<Value> written;
  Engine engine{registry, [&written](double /*now*/, const std::vector<Event>& events) {
                  for (const Event& event : events) {
                    if (const auto* key = std::get_if<KeyWritten>(&event)) {
                      written.push_back(key->value->value());
                    }
                  }
                }};
  engine.start(*std::move(tree));
  EXPECT_EQ(engine.tick(1), Status::Running);
  EXPECT_EQ(engine.tick(2), Status::Success);
  EXPECT_EQ(written, (std::vector<Value>{Route{.legs = {1}}, "old", Route{.legs = {1}},
                                         Route{.legs = {2}}, "new", Route{.legs = {2}}}));
}

struct Steer : Action {
  In<double> heading{this, "heading", "degrees", Ref{"example.heading"}};
  Out<double> rudder{this, "rudder", "degrees", Ref{"helm.rudder"}};
  Out<double> log{this, "log", "degrees"};
  In<double> leader{this, "leader", "degrees", Ref{"peer.scout.example.heading"}};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

TEST(Unprovided, NamesEachKeyNoIoDeclaresAndTheNodePortsThatDefaultToIt) {
  Registry registry;
  registry.add<Steer>("Steer", "");
  registry.add<Steer>("Hold", "");
  EXPECT_EQ(
      unprovided(registry),
      (std::vector<std::string>{"no Io declares 'example.heading': Steer.heading, Steer.leader, "
                                "Hold.heading, Hold.leader",
                                "no Io declares 'helm.rudder': Steer.rudder, Hold.rudder"}));

  const auto none = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
    return std::make_unique<Io>();
  };
  registry.add(IoManifest{.name = "compass",
                          .description = "",
                          .telemetry = {telemetry("example.heading", Type::Float, "degrees")},
                          .commands = {},
                          .make = none});
  EXPECT_EQ(unprovided(registry),
            std::vector<std::string>{"no Io declares 'helm.rudder': Steer.rudder, Hold.rudder"});

  registry.add(IoManifest{.name = "helm",
                          .description = "",
                          .telemetry = {},
                          .commands = {command("helm.rudder", Type::Float, "degrees", 1)},
                          .make = none});
  EXPECT_EQ(unprovided(registry), std::vector<std::string>{});
}

}  // namespace
