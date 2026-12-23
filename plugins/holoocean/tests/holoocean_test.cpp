#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

extern "C" void poseidon_register(poseidon::Registry& registry);

namespace {
using marine::GeoPosition2D;
using marine::LocalPosition2D;
using poseidon::Settings;
using poseidon::Value;
using Floats = std::vector<double>;

// The engine as the adapter sees it. Telemetry arrives on the adapter's own thread.
struct World : poseidon::Ingest, poseidon::Commands {
  std::mutex mutex;
  std::condition_variable pushed;
  std::map<std::string, Value, std::less<>> seen;
  std::map<std::string, Value, std::less<>> commanded;

  void push(std::string_view key, Value value) override {
    const std::scoped_lock lock{mutex};
    seen.insert_or_assign(std::string{key}, std::move(value));
    pushed.notify_all();
  }
  [[nodiscard]] const Value* get(std::string_view key) const override {
    const auto found = commanded.find(key);
    return found == commanded.end() ? nullptr : &found->second;
  }
  [[nodiscard]] double now() const override { return 0; }

  void forget() {
    const std::scoped_lock lock{mutex};
    seen.clear();
  }
  // Waits until every one of `count` keys has arrived, and returns what was seen.
  std::map<std::string, Value, std::less<>> wait(std::size_t count) {
    std::unique_lock lock{mutex};
    pushed.wait_for(lock, std::chrono::seconds{5}, [&] { return seen.size() >= count; });
    return seen;
  }
};

// The bridge's end of the link: a UDP socket on this machine.
class Bridge {
 public:
  Bridge() {
    address_.sin_family = AF_INET;
    address_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const timeval patience{.tv_sec = 5, .tv_usec = 0};
    if (setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience) != 0 ||
        bind(fd_, generic(), size_) != 0 || getsockname(fd_, generic(), &size_) != 0) {
      throw std::runtime_error("no socket");
    }
  }
  ~Bridge() { close(fd_); }
  Bridge(const Bridge&) = delete;
  Bridge& operator=(const Bridge&) = delete;
  Bridge(Bridge&&) = delete;
  Bridge& operator=(Bridge&&) = delete;

  [[nodiscard]] Settings settings() const {
    return {{"host", "127.0.0.1"}, {"port", std::int64_t{ntohs(address_.sin_port)}}};
  }
  // The next datagram. `reply` then goes to whoever sent it.
  std::string receive() {
    std::array<char, 512> bytes{};
    const ssize_t size = recvfrom(fd_, bytes.data(), bytes.size(), 0, generic(), &size_);
    return size > 0 ? std::string{bytes.data(), static_cast<std::size_t>(size)} : std::string{};
  }
  void reply(std::string_view text) { sendto(fd_, text.data(), text.size(), 0, generic(), size_); }

 private:
  // The sockets API takes every kind of address by a pointer to this one.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  sockaddr* generic() { return reinterpret_cast<sockaddr*>(&address_); }

  int fd_ = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in address_{};
  socklen_t size_ = sizeof address_;
};

struct HoloOceanTest : testing::Test {
  HoloOceanTest() { poseidon_register(registry); }
  std::unique_ptr<poseidon::Io> make(const Settings& settings) {
    return registry.ios().front().make(world, settings);
  }
  // The same, with a bridge that answers: the adapter waits for that.
  std::unique_ptr<poseidon::Io> meet(const Settings& settings) {
    const std::jthread answer{[this] {
      greeting = bridge.receive();
      bridge.reply("v2 0 0 0 0 0 1 1 0 0");
    }};
    return make(settings);
  }
  poseidon::Registry registry;
  World world;
  Bridge bridge;
  std::string greeting;
};

// A tree that flies from the first tick, as the fallback tree does after a restart, needs it.
TEST_F(HoloOceanTest, HasHeardThePlatformBeforeTheFirstTick) {
  const auto adapter = meet(bridge.settings());
  const auto heard = world.wait(0);
  // Every key but the current, which the bridge does not tell, and the one that needs an origin,
  // when none was given.
  EXPECT_EQ(heard.size(), registry.ios().front().telemetry.size() - 2);
  EXPECT_EQ(from_value<marine::PlatformSpec>(heard.at("platform.spec")),
            (marine::PlatformSpec{.type = marine::VehicleType::Underwater,
                                  .min_speed = 0,
                                  .max_speed = 2,
                                  .yaw_rate = 0.35,
                                  .max_depth = 100}));
  EXPECT_FALSE(heard.contains("nav.geo_position") || heard.contains("nav.current"));
}

TEST_F(HoloOceanTest, SendsTheSetpointsOfItsVehicle) {
  Settings settings = bridge.settings();
  settings["vehicle"] = "auv2";
  const auto adapter = meet(settings);
  // Nobody commands: stop, surface, payload off, and hold the yaw.
  EXPECT_EQ(greeting, "v2 auv2 nan 0 0 0");
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), greeting);
  world.commanded = {{"autopilot.yaw", 1.5},
                     {"autopilot.speed", 1.0},
                     {"autopilot.depth", 5.0},
                     {"payload.enable", true}};
  adapter->send(world);
  std::string sent = greeting;
  while (sent == greeting) {  // a slow machine has sent more than one
    sent = bridge.receive();
  }
  EXPECT_EQ(sent, "v2 auv2 1.5 1 5 1");
  // Each command is safe on its own, and one that is no number counts as not commanded.
  world.commanded = {{"autopilot.yaw", 0.75},
                     {"autopilot.depth", std::numeric_limits<double>::quiet_NaN()}};
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), "v2 auv2 0.75 0 0 0");
  world.commanded = {{"autopilot.depth", 500.0}};  // deeper than it goes
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), "v2 auv2 nan 0 100 0");
  world.commanded = {};
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), greeting);
}

TEST_F(HoloOceanTest, PushesEveryProfileKeyOfAWholeDatagram) {
  Settings settings = bridge.settings();
  settings["geo_origin"] = GeoPosition2D{.latitude = 60, .longitude = 5};
  const auto adapter = meet(settings);
  world.forget();
  // The last is whole, but of the version that had its heading in degrees.
  for (const std::string_view bad : {"", "v2 1 2 3", "v2 1 2 nan 1.5 1 1 0.5 0 1",
                                     "v2 1 2 3 1.5 1 7 1 0 1", "1.5 -2 3 90 0.75 1 0.5 0 1"}) {
    bridge.reply(bad);
  }
  bridge.reply("v2 1.5 -2 3 1.25 0.75 1 0.5 0 1");
  // But nav.current, and the vehicle's specification, which came once, at the start.
  const std::size_t keys = registry.ios().front().telemetry.size() - 2;
  EXPECT_EQ(world.wait(keys),
            (std::map<std::string, Value, std::less<>>{
                {"nav.position", LocalPosition2D{.north = 1.5, .east = -2}},
                {"nav.geo_position",
                 marine::to_geo({.latitude = 60, .longitude = 5}, {.north = 1.5, .east = -2})},
                {"nav.depth", 3.0},
                {"nav.yaw", 1.25},
                {"nav.speed", 0.75},
                {"autopilot.engaged", true},
                {"engineering.battery", 0.5},
                {"payload.active", false},
                {"comms.connected", true}}));
}

TEST_F(HoloOceanTest, OutlivesABridgeThatIsNotThere) {
  Settings settings = bridge.settings();
  settings["port"] = std::int64_t{1};  // nobody listens: each send is refused
  const auto begin = std::chrono::steady_clock::now();
  const auto adapter = make(settings);
  const auto waited = std::chrono::steady_clock::now() - begin;
  EXPECT_GE(waited, std::chrono::seconds{2});  // for a bridge that may be on its way
  testing::internal::CaptureStderr();
  for (int tick = 0; tick < 15; ++tick) {
    EXPECT_NO_THROW(adapter->send(world));
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
  }
  const std::string said = testing::internal::GetCapturedStderr();
  EXPECT_NE(said.find("no telemetry of auv1 from 127.0.0.1:1."), std::string::npos) << said;
  EXPECT_EQ(said.find("no telemetry"), said.rfind("no telemetry"));  // once
}

TEST_F(HoloOceanTest, RefusesSettingsItDoesNotKnow) {
  for (const Settings& bad :
       {Settings{{"hots", "127.0.0.1"}}, Settings{{"port", std::int64_t{0}}},
        Settings{{"port", std::int64_t{65536}}}, Settings{{"port", "7500"}}, Settings{{"host", ""}},
        Settings{{"vehicle", "auv 0"}}, Settings{{"vehicle", 1.0}}, Settings{{"geo_origin", 60.0}},
        Settings{{"geo_origin", GeoPosition2D{.latitude = 90, .longitude = 0}}}}) {
    EXPECT_THROW(make(bad), std::invalid_argument);
  }
}
}  // namespace
