#include <gtest/gtest.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;

struct FakeContext : TickContext {
  std::map<std::size_t, Stored> ports;
  std::map<std::size_t, Reading> keys;
  std::vector<std::string> faults;

  [[nodiscard]] Reading input(std::size_t port) const override {
    const auto key = keys.find(port);
    Reading reading = key == keys.end() ? Reading{} : key->second;
    if (const auto found = ports.find(port); found != ports.end()) {
      reading.stored = &found->second;
    }
    return reading;
  }
  void output(std::size_t port, Value value) override {
    ports.insert_or_assign(port, Stored{std::move(value)});
  }
  [[nodiscard]] double now() const override { return 0; }
  void fault(std::string_view what) override { faults.emplace_back(what); }
  Status tick_child() override { return Status::Failure; }
};

std::string_view not_negative(const Value& value) {
  return std::get<std::int64_t>(value) >= 0 ? "" : "zero or more";
}

struct Countdown : Action {
  In<std::int64_t> ticks{this, "ticks", "ticks to run", std::int64_t{3}, not_negative};
  Out<std::int64_t> remaining{this, "left", "ticks left", Ref{"mission.left"}};
  In<std::optional<bool>> boom{this, "boom", "throws once set"};
  std::int64_t left = 0;
  std::vector<StopReason> stops;

  Status on_start(TickContext& ctx) override {
    left = ticks(ctx);
    return left > 0 ? Status::Running : Status::Success;
  }
  Status on_tick(TickContext& ctx) override {
    if (boom(ctx)) {
      throw std::runtime_error("boom");
    }
    remaining.set(ctx, --left);
    return left > 0 ? Status::Running : Status::Success;
  }
  void on_stop(ReadContext& /*ctx*/, StopReason why) override { stops.push_back(why); }
};
std::size_t place(const Node& node, std::string_view name) {
  const auto found = std::ranges::find(node.ports(), name, &Port::name);
  return static_cast<std::size_t>(found - node.ports().begin());
}

TEST(Action, StartsTicksAndStopsOnceWhenItCompletes) {
  FakeContext ctx;
  Countdown action;
  ctx.output(place(action, "ticks"), std::int64_t{2});
  EXPECT_EQ(action.tick(ctx), Status::Running);
  EXPECT_EQ(action.tick(ctx), Status::Running);
  EXPECT_TRUE(action.stops.empty());
  EXPECT_EQ(action.tick(ctx), Status::Success);
  EXPECT_EQ(ctx.ports.at(place(action, "left")).value(), Value{std::int64_t{0}});
  EXPECT_EQ(action.stops, std::vector{StopReason::Completed});
}

TEST(State, IsClearedSavedAndRestoredInThePlaceItWasDeclared) {
  struct Survey : Condition {
    State<int> line{this, 1};
    State<std::vector<bool>> seen{this};
    State<std::optional<double>> depth{this, {}, Lasts::Mission};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  Survey flown;
  EXPECT_EQ(*flown.line, 1);
  *flown.line += 6;
  flown.seen->push_back(true);
  *flown.depth = 2.5;
  ASSERT_EQ(flown.states().size(), 3);
  EXPECT_EQ(flown.states().at(0)->lasts(), Lasts::Run);
  EXPECT_EQ(flown.states().at(2)->lasts(), Lasts::Mission);

  Survey next;
  for (std::size_t state = 0; state < 3; ++state) {
    next.states().at(state)->restore(flown.states().at(state)->save());
  }
  EXPECT_EQ(*next.line, 7);
  EXPECT_EQ(*next.seen, std::vector{true});
  EXPECT_EQ(*next.depth, 2.5);
  next.states().at(2)->restore(Value{std::int64_t{3}});
  EXPECT_EQ(*next.depth, 3.0);
  EXPECT_THROW(next.states().at(0)->restore(Value{"seven"}), std::invalid_argument);

  next.states().at(0)->clear();
  EXPECT_EQ(*next.line, 1);
}

TEST(State, IsRefusedWithAnInitialValueThatNoValueCanHold) {
  struct Huge : Condition {
    State<std::uint64_t> size{this, std::numeric_limits<std::uint64_t>::max()};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  Registry registry;
  EXPECT_THROW(registry.add<Huge>("Huge", ""), std::invalid_argument);
}

TEST(Action, StopsOnceWithTheReasonWhenPreemptedAndRestartsAfter) {
  FakeContext ctx;
  Countdown action;
  ctx.output(place(action, "ticks"), std::int64_t{5});
  action.tick(ctx);
  action.stop(ctx, StopReason::Preempted);
  action.stop(ctx, StopReason::Preempted);
  EXPECT_EQ(action.stops, std::vector{StopReason::Preempted});
  action.tick(ctx);
  EXPECT_EQ(action.left, 5);
}

TEST(Action, AfterAThrowInStartOrTickItIsStoppedOnceAndTheNextTickStartsAgain) {
  FakeContext ctx;
  Countdown action;
  EXPECT_THROW(action.tick(ctx), std::runtime_error);
  EXPECT_TRUE(action.stops.empty());
  action.stop(ctx, StopReason::Completed);
  EXPECT_EQ(action.stops, std::vector{StopReason::Completed});

  ctx.output(place(action, "ticks"), std::int64_t{5});
  EXPECT_EQ(action.tick(ctx), Status::Running);
  ctx.output(place(action, "boom"), true);
  EXPECT_THROW(action.tick(ctx), std::runtime_error);
  action.stop(ctx, StopReason::Completed);
  EXPECT_EQ(action.stops.size(), 2);
  action.stop(ctx, StopReason::Preempted);
  EXPECT_EQ(action.stops.size(), 2);
}

template <class Context>
concept Writes = requires(const Out<double>& port, Context& ctx) { port.set(ctx, 1.0); };
template <class Context>
concept Reads = requires(const In<double>& port, Context& ctx) {
  port(ctx);
  port.sample(ctx);
};

TEST(Action, AWriteInOnStopDoesNotCompile) {
  static_assert(
      std::same_as<decltype(&Action::on_stop), void (Action::*)(ReadContext&, StopReason)>);
  static_assert(std::same_as<decltype(&Node::stop), void (Node::*)(ReadContext&, StopReason)>);
  static_assert(Reads<ReadContext> && !Writes<ReadContext>);
  static_assert(Reads<TickContext> && Writes<TickContext>);
}

TEST(Condition, MapsBoolToStatus) {
  struct IsSet : Condition {
    In<std::optional<bool>> flag{this, "flag", ""};
    bool evaluate(TickContext& ctx) override { return flag(ctx).has_value(); }
  };
  FakeContext ctx;
  IsSet condition;
  EXPECT_EQ(condition.tick(ctx), Status::Failure);
  ctx.output(place(condition, "flag"), true);
  EXPECT_EQ(condition.tick(ctx), Status::Success);
}

TEST(Ports, AreTheNodesManifest) {
  const NodeManifest manifest = poseidon::manifest<Countdown>("Countdown", "Counts down.");
  EXPECT_EQ(manifest.kind, Kind::Action);
  EXPECT_NE(manifest.make(), nullptr);
  EXPECT_EQ(manifest.ports,
            (std::vector<Port>{
                in("ticks", Type::Int, "ticks to run", std::int64_t{3}, not_negative),
                out("left", Type::Int, "ticks left", Ref{"mission.left"}),
                in("boom", type_of<std::optional<bool>>(), "throws once set"),
            }));
}

TEST(Ports, ARequiredInputWithNoValueFailsTheNodeByName) {
  FakeContext ctx;
  Countdown action;
  try {
    action.tick(ctx);
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(), "input port 'ticks' has no value");
  }
}

TEST(Ports, ASampleTellsStaleFromUnsetFromUnboundAndNewFromSeen) {
  struct Reader : Condition {
    In<std::optional<double>> range{this, "range", "metres"};
    In<double> needed{this, "needed", "metres"};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  const Reader node;
  const std::size_t range = place(node, "range");
  FakeContext ctx;
  const Sample<std::optional<double>> unbound = node.range.sample(ctx);
  EXPECT_EQ(unbound.value, nullptr);
  EXPECT_FALSE(unbound.bound);

  const Key key = telemetry("example.range", Type::Float, "metres", 0.5);
  ctx.keys[range] = {.key = &key};
  const auto unset = node.range.sample(ctx);
  EXPECT_EQ(unset.value, nullptr);
  EXPECT_TRUE(unset.bound);
  EXPECT_FALSE(unset.age < 1e9);
  EXPECT_EQ(unset.tick, 0);

  ctx.output(range, 12.5);
  ctx.keys[range] = {.age = 0.25, .tick = 7, .key = &key};
  const auto fresh = node.range.sample(ctx);
  static_assert(std::same_as<decltype(fresh.value), const double*>);
  ASSERT_NE(fresh.value, nullptr);
  EXPECT_EQ(*fresh.value, 12.5);
  EXPECT_EQ(fresh.value, node.range.sample(ctx).value);
  EXPECT_EQ(fresh.age, 0.25);
  EXPECT_EQ(fresh.tick, 7);

  ctx.ports.clear();
  ctx.keys[range].age = 0.75;
  const auto stale = node.range.sample(ctx);
  EXPECT_EQ(stale.value, nullptr);
  EXPECT_EQ(stale.age, 0.75);
  EXPECT_EQ(stale.tick, 7);

  EXPECT_EQ(node.needed.sample(ctx).value, nullptr);
  ctx.output(place(node, "needed"), 3.0);
  const double* needed = node.needed.sample(ctx).value;
  ASSERT_NE(needed, nullptr);
  EXPECT_EQ(*needed, 3.0);
  EXPECT_EQ(node.needed.sample(ctx).age, 0);
  EXPECT_EQ(node.needed.sample(ctx).tick, 1);
  EXPECT_TRUE(node.needed.sample(ctx).bound);
  ctx.output(range, "far");
  EXPECT_THROW(static_cast<void>(node.range.sample(ctx)), std::runtime_error);
}

struct Track {
  static inline int made = 0;
  Track() { ++made; }
  std::vector<double> points;
};
POSEIDON_STRUCT(Track, "example.Track", points)

TEST(Ports, AReadLendsOneConversionToEveryReader) {
  struct Reader : Condition {
    In<Track> track{this, "track", ""};
    In<std::string> name{this, "name", ""};
    In<std::optional<Track>> maybe{this, "maybe", ""};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  const Reader one;
  const Reader other;
  FakeContext ctx;
  Track sent;
  sent.points = {1, 2};
  ctx.output(place(one, "track"), sent);
  ctx.output(place(one, "name"), "north");
  Track::made = 0;
  const Track& lent = one.track(ctx);
  EXPECT_EQ(&one.track(ctx), &lent);
  EXPECT_EQ(&other.track(ctx), &lent);
  EXPECT_EQ(lent.points, sent.points);
  EXPECT_EQ(Track::made, 1);
  EXPECT_EQ(&one.name(ctx), std::get_if<std::string>(&ctx.ports.at(place(one, "name")).value()));
  EXPECT_EQ(one.maybe(ctx).has_value(), false);
  EXPECT_EQ(&one.maybe(ctx), &other.maybe(ctx));
}

NodeManifest countdown(const std::string& name, Value ticks) {
  NodeManifest manifest = poseidon::manifest<Countdown>(name, "Counts down.");
  manifest.ports.front().fallback = std::move(ticks);
  return manifest;
}

TEST(Registry, FindsNodesAndRejectsDuplicatesAndBadDefaults) {
  Registry registry;
  registry.add(countdown("Countdown", std::int64_t{3}));
  const NodeManifest* found = registry.find_node("Countdown");
  ASSERT_NE(found, nullptr);
  EXPECT_NE(found->make(), nullptr);
  EXPECT_EQ(registry.find_node("Missing"), nullptr);

  EXPECT_THROW(registry.add(countdown("Countdown", std::int64_t{3})), std::invalid_argument);
  EXPECT_THROW(registry.add(countdown("BadDefault", 1.5)), std::invalid_argument);
  EXPECT_THROW(registry.add(countdown("DefaultFailsItsCheck", std::int64_t{-1})),
               std::invalid_argument);
  NodeManifest twice = countdown("DuplicatePort", std::int64_t{3});
  twice.ports.push_back(in("left", Type::Int, "same name as the output"));
  EXPECT_THROW(registry.add(std::move(twice)), std::invalid_argument);
}

struct Place {
  double latitude = std::numeric_limits<double>::quiet_NaN();
  double longitude = std::numeric_limits<double>::quiet_NaN();
};
POSEIDON_STRUCT(Place, "example.Place", latitude, longitude)

TEST(Registry, RefusesAPortWhoseDefaultIsNotANumber) {
  struct Show : Condition {
    In<Place> at{this, "at", "", Place{.latitude = 60}};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  struct Trace : Condition {
    In<std::vector<Place>> along{this, "along", "", std::vector<Place>{Place{}}};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  struct Go : Condition {
    In<double> speed{this, "speed", "", std::numeric_limits<double>::quiet_NaN()};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  const auto refusal = [](NodeManifest manifest) -> std::string {
    try {
      Registry{}.add(std::move(manifest));
    } catch (const std::invalid_argument& error) {
      return error.what();
    }
    return "";
  };
  EXPECT_EQ(refusal(poseidon::manifest<Show>("Show", "")),
            "Show.at: default field 'longitude' is not a number");
  EXPECT_EQ(refusal(poseidon::manifest<Trace>("Trace", "")),
            "Trace.along: default field '[0].latitude' is not a number");
  EXPECT_EQ(refusal(poseidon::manifest<Go>("Go", "")), "Go.speed: default is not a number");
}

TEST(Ports, ADefaultIsATAsABracedTWouldTakeIt) {
  struct Speeds : Condition {
    In<double> whole{this, "whole", "", 1};
    In<std::optional<double>> maybe{this, "maybe", "", 2.5};
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  const Speeds node;
  EXPECT_EQ(node.ports().at(0).fallback, Binding{Value{1.0}});
  EXPECT_EQ(node.ports().at(1).fallback, Binding{Value{2.5}});
  using Whole = In<std::int64_t>;
  using Flag = In<bool>;
  using Float = In<double>;
  static_assert(!std::constructible_from<Whole, Node*, const char*, const char*, double>);
  static_assert(!std::constructible_from<Flag, Node*, const char*, const char*, const char*>);
  static_assert(!std::constructible_from<Float, Node*, const char*, const char*, bool>);
  static_assert(!std::constructible_from<Float, Node*, const char*, const char*, const char*>);
}

TEST(Ports, ACheckIsNotAskedOfNothingAndOneThatThrowsIsAnAnswer) {
  const Port ticks = in("ticks", type_of<std::optional<std::int64_t>>(), "", {}, not_negative);
  EXPECT_EQ(unmet(ticks, Value{}), "");
  EXPECT_EQ(unmet(ticks, Value{std::int64_t{-1}}), "zero or more");
  EXPECT_EQ(unmet(ticks, Value{"many"}), "a value its check can read: the check threw");
  EXPECT_EQ(unmet(in("free", Type::Int, ""), Value{std::int64_t{-1}}), "");
}

TEST(Registry, NamesANodeWhoseConstructorThrows) {
  struct NoHardware : Condition {
    NoHardware() { throw std::runtime_error("no hardware"); }
    bool evaluate(TickContext& /*ctx*/) override { return true; }
  };
  Registry registry;
  try {
    registry.add<NoHardware>("Sonar", "");
    FAIL();
  } catch (const std::invalid_argument& error) {
    EXPECT_STREQ(error.what(), "node 'Sonar' could not be made: no hardware");
  }
}

TEST(Registry, RejectsDuplicateAndUnusableIo) {
  Registry registry;
  const auto make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
    return std::make_unique<Io>();
  };
  const auto sim = [&make](std::string name, Key cmd) {
    return IoManifest{.name = std::move(name),
                      .description = "",
                      .telemetry = {telemetry("example.speed", Type::Float, "m/s", 1.0)},
                      .commands = {std::move(cmd)},
                      .make = make};
  };
  const Key speed = command("cmd.speed", Type::Float, "m/s", 2.0);
  registry.add(sim("sim", speed));
  EXPECT_EQ(registry.ios().size(), 1);
  EXPECT_THROW(registry.add(sim("sim", speed)), std::invalid_argument);

  IoManifest unusable = sim("no_factory", speed);
  unusable.make = nullptr;
  EXPECT_THROW(registry.add(std::move(unusable)), std::invalid_argument);

  const double nan = std::numeric_limits<double>::quiet_NaN();
  for (const Key& bad :
       {command("cmd.speed", Type::Float, "negative age", -1.0),
        command("cmd.speed", Type::Float, "no age", nan),
        command("cmd.speed", Type::Float, "never released",
                std::numeric_limits<double>::infinity()),
        command("example.speed", Type::Float, "also telemetry", 2.0),
        command("peer.scout.speed", Type::Float, "another robot's", 2.0),
        shared(command("cmd.speed", Type::Float, "good for no time there", 2.0), 0),
        shared(command("cmd.speed", Type::Float, "no age there", 2.0), nan)}) {
    EXPECT_THROW(registry.add(sim("bad", bad)), std::invalid_argument) << bad.description;
  }
}

TEST(Registry, RejectsDuplicateAndUnusableLinks) {
  Registry registry;
  const auto none = [](Mesh& /*mesh*/, const Settings& /*settings*/) {
    return std::unique_ptr<Link>{};
  };
  registry.add(LinkManifest{.name = "radio", .description = "", .make = none});
  EXPECT_EQ(registry.links().size(), 1);
  for (const LinkManifest& bad :
       {LinkManifest{.name = "radio", .description = "a second", .make = none},
        LinkManifest{.name = "", .description = "no name", .make = none},
        LinkManifest{.name = "modem", .description = "no factory", .make = nullptr}}) {
    EXPECT_THROW(registry.add(bad), std::invalid_argument) << bad.description;
  }
}
}  // namespace
