#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/api/catalog.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/api/values.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/triton/values.hpp"

namespace example {
struct Point {
  double x = 0;
  double y = 0;
};
POSEIDON_STRUCT(Point, "example.Point", x, y)
}  // namespace example

namespace {
using namespace poseidon;
namespace msg = triton::v1;

struct Drive : Action {
  Status on_tick(TickContext& ctx) override {
    speed.set(ctx, 2.5);
    return Status::Running;
  }
  Out<double> speed{this, "speed", "", Ref{"example.speed"}};
};

struct ValuesTest : testing::Test {
  static Registry vehicle(Ingest*& ingest) {
    Registry registry;
    add_composites(registry);
    registry.add<Drive>("Drive", "");
    registry.add(IoManifest{
        .name = "vehicle",
        .description = "",
        .telemetry = {shared(telemetry("example.at", type_of<example::Point>(), "Where", 1.5), 60),
                      telemetry("example.label", Type::String, ""),
                      telemetry("example.wind", type_of<std::optional<double>>(), "")},
        .commands = {command("example.speed", Type::Float, "m/s", 1)},
        .make = [&ingest](Ingest& its, const Settings& /*settings*/) {
          ingest = &its;
          return std::make_unique<Io>();
        }});
    return registry;
  }
  void tick() { engine.tick(++now); }
  [[nodiscard]] msg::ReadKeysReply read(const std::vector<std::string>& keys = {}) const {
    msg::ReadKeysRequest request;
    request.mutable_keys()->Assign(keys.begin(), keys.end());
    msg::ReadKeysReply reply;
    values.read(request, reply,
                {.tick = 9, .in_order_of_declared_keys = engine.world_in_order_of_declared_keys()});
    msg::ReadKeysReply received;
    EXPECT_TRUE(received.ParseFromString(reply.SerializeAsString()));
    return received;
  }
  [[nodiscard]] msg::KeyValue read_one(const std::string& key) const {
    const msg::ReadKeysReply reply = read({key});
    EXPECT_EQ(reply.values_size(), 1);
    EXPECT_EQ(reply.values(0).key(), key);
    return reply.values(0);
  }

  Ingest* ingest = nullptr;
  Registry registry = vehicle(ingest);
  Engine engine{registry};
  api::Values values{registry, 7};
  double now = 0;
};

TEST_F(ValuesTest, GivesEveryKeyInTheOrderOfTheCatalog) {
  const MissionLibrary library{registry, {}, nullptr};
  const api::Catalog catalog{
      registry, library, {.id = "0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41", .name = "auv1"}};
  msg::ListKeysReply listed;
  catalog.keys({}, listed);
  const msg::ReadKeysReply all = read();
  EXPECT_EQ(all.boot(), 7);
  EXPECT_EQ(all.tick(), 9);
  ASSERT_EQ(all.values_size(), 4);
  ASSERT_EQ(listed.keys_size(), 4);
  for (int place = 0; place < 4; ++place) {
    EXPECT_EQ(all.values(place).key(), listed.keys(place).name());
  }
  EXPECT_EQ(listed.keys(0).type().name(), "example.Point");
  EXPECT_EQ(listed.keys(0).role(), msg::KEY_ROLE_TELEMETRY);
  EXPECT_EQ(listed.keys(0).description(), "Where");
  EXPECT_EQ(listed.keys(0).max_age_ms(), 1500);
  EXPECT_TRUE(listed.keys(0).shared());
  EXPECT_EQ(listed.keys(0).shared_max_age_ms(), 60'000);
  EXPECT_FALSE(listed.keys(1).has_max_age_ms());
  EXPECT_FALSE(listed.keys(1).shared());
  EXPECT_FALSE(listed.keys(1).has_shared_max_age_ms());
  EXPECT_EQ(listed.keys(3).name(), "example.speed");
  EXPECT_EQ(listed.keys(3).role(), msg::KEY_ROLE_COMMAND);
}

TEST_F(ValuesTest, TellsAKeyWithoutAValueFromOneThatHoldsNothing) {
  tick();
  EXPECT_FALSE(read_one("example.wind").has_value());
  EXPECT_FALSE(read_one("example.wind").has_age_ms());
  ingest->push("example.wind", Value{});
  tick();
  EXPECT_TRUE(read_one("example.wind").has_value());
  EXPECT_EQ(read_one("example.wind").value().kind_case(), msg::Value::KIND_NOT_SET);
  EXPECT_TRUE(read_one("example.wind").has_age_ms());
}

TEST_F(ValuesTest, GivesAValueUntilItsMaxAgeAndItsAgeAfterThat) {
  ingest->push("example.at", example::Point{.x = 3, .y = 4});
  tick();
  tick();
  const msg::KeyValue held = read_one("example.at");
  EXPECT_EQ(held.age_ms(), 1000);
  ASSERT_EQ(held.value().struct_value().items_size(), 2);
  EXPECT_EQ(held.value().struct_value().items(1).float_value(), 4);
  tick();
  const msg::KeyValue old = read_one("example.at");
  EXPECT_FALSE(old.has_value());
  EXPECT_EQ(old.age_ms(), 2000);
}

TEST_F(ValuesTest, GivesACommandForAsLongAsTheMissionGivesIt) {
  TreeDef mission{.name = "drive", .keys = {}, .root = {}};
  mission.root.type = "Drive";
  engine.start(compile(mission, registry).value());
  tick();
  EXPECT_EQ(read_one("example.speed").value().float_value(), 2.5);
  engine.stop();
  tick();
  EXPECT_FALSE(read_one("example.speed").has_value());
  EXPECT_FALSE(read_one("example.speed").has_age_ms());
}

TEST_F(ValuesTest, StaysReadableWhateverTextAnIoPushes) {
  ingest->push("example.label", Value{std::string{"Zo\xeb"}});
  tick();
  EXPECT_EQ(read_one("example.label").value().string_value(), "Zo?");
}

TEST_F(ValuesTest, GivesTheKeysInTheOrderAsked) {
  const msg::ReadKeysReply reply = read({"example.speed", "example.at"});
  ASSERT_EQ(reply.values_size(), 2);
  EXPECT_EQ(reply.values(0).key(), "example.speed");
  EXPECT_EQ(reply.values(1).key(), "example.at");
}

TEST_F(ValuesTest, NamesTheKeyItDoesNotHave) {
  const msg::ReadKeysReply reply = read({"example.at", "example.where"});
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(reply.header().message(),
            "this Core has no key 'example.where'. catalog/keys lists them");
  EXPECT_EQ(reply.values_size(), 0);
}

TEST_F(ValuesTest, MakesNoMoreThanAReplyHoldsHoweverOftenAKeyIsAsked) {
  ingest->push("example.label", Value{std::string(1'000'000, 'x')});
  tick();
  const msg::ReadKeysReply reply = read(std::vector<std::string>(500, "example.label"));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_UNSUPPORTED);
}

TEST_F(ValuesTest, StopsMakingAValueOnceItIsLargerThanItsRoom) {
  const Key key = telemetry("example.path", type_of<std::vector<double>>(), "");
  const auto path = std::make_shared<const Stored>(Value{List(100'000, Value{1.5})});
  msg::KeyValue sent;
  EXPECT_FALSE(api::show(sent, key, {.in_force = path, .age = 0}, 1100));
  EXPECT_EQ(sent.value().list_value().items_size(), 100);
  msg::KeyValue whole;
  EXPECT_TRUE(api::show(whole, key, {.in_force = path, .age = 0}, 1'100'000));
  EXPECT_EQ(whole.value().list_value().items_size(), 100'000);
}

TEST_F(ValuesTest, NamesTheKeyThatIsTooLargeAndGivesTheOthers) {
  ingest->push("example.label", Value{std::string(9'000'000, 'x')});
  tick();
  const msg::ReadKeysReply all = read();
  EXPECT_EQ(all.header().code(), msg::RESULT_CODE_UNSUPPORTED);
  EXPECT_EQ(all.header().message(),
            "with 'example.label' the values are over the 8388608 bytes of a reply: name fewer "
            "keys");
  EXPECT_EQ(all.values_size(), 0);
  EXPECT_EQ(read({"example.at", "example.wind"}).values_size(), 2);
}
}  // namespace
