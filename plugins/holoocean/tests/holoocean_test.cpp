#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "poseidon/core/engine/loader.hpp"
#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

extern "C" void poseidon_register(poseidon::Registry& registry);

namespace {
using marine::GeoPosition2D;
using marine::LocalPosition2D;
using poseidon::Settings;
using poseidon::Value;
using Floats = std::vector<double>;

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
  bool wait_for(std::string_view key, const Value& value) {
    std::unique_lock lock{mutex};
    return pushed.wait_for(lock, std::chrono::seconds{5}, [&] {
      const auto found = seen.find(key);
      return found != seen.end() && found->second == value;
    });
  }
  std::map<std::string, Value, std::less<>> wait(std::size_t count) {
    std::unique_lock lock{mutex};
    pushed.wait_for(lock, std::chrono::seconds{5}, [&] { return seen.size() >= count; });
    return seen;
  }
};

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
  std::string receive() {
    std::array<char, 512> bytes{};
    const ssize_t size = recvfrom(fd_, bytes.data(), bytes.size(), 0, generic(), &size_);
    return size > 0 ? std::string{bytes.data(), static_cast<std::size_t>(size)} : std::string{};
  }
  void reply(std::string_view text) { sendto(fd_, text.data(), text.size(), 0, generic(), size_); }

 private:
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  sockaddr* generic() { return reinterpret_cast<sockaddr*>(&address_); }

  int fd_ = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in address_{};
  socklen_t size_ = sizeof address_;
};

constexpr std::array<std::string_view, 2> kNotReportedAtFirst{"nav.altitude", "detector.contact"};

struct AdapterTest : testing::Test {
  std::unique_ptr<poseidon::Io> make(const Settings& settings) {
    return registry.ios().front().make(world, settings);
  }
  std::unique_ptr<poseidon::Io> meet(const Settings& settings) {
    auto adapter = make(settings);
    adapter->send(world);
    greeting = bridge.receive();
    bridge.reply("v4 0 0 0 0 0 1 1 0 0 0.7 2 0.1 0 0 0 0 0 0 0");
    return adapter;
  }
  [[nodiscard]] std::size_t reported() const {
    return registry.ios().front().telemetry.size() - kNotReportedAtFirst.size();
  }
  poseidon::Registry registry;
  World world;
  Bridge bridge;
  std::string greeting;
};

struct HoloOceanTest : AdapterTest {
  HoloOceanTest() { poseidon_register(registry); }
};

struct SurfaceHoloOceanTest : AdapterTest {
  SurfaceHoloOceanTest() {
    EXPECT_EQ(poseidon::load_plugins(SURFACE_DIR, registry), std::vector<std::string>{});
  }
};

TEST_F(HoloOceanTest, HearsThePlatformOnceItHasSentItsFirstCommand) {
  const auto adapter = meet(bridge.settings());
  const auto heard = world.wait(reported() - 1);
  EXPECT_EQ(heard.size(), reported() - 1);
  EXPECT_FALSE(heard.contains("nav.geo_position"));
  for (const std::string_view key : kNotReportedAtFirst) {
    EXPECT_FALSE(heard.contains(key)) << key;
  }
}

TEST_F(HoloOceanTest, SendsTheSetpointsOfItsVehicle) {
  Settings settings = bridge.settings();
  settings["vehicle"] = "auv2";
  const auto adapter = meet(settings);
  EXPECT_EQ(greeting, "v4 auv2 nan 0 0 0");
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), greeting);
  world.commanded = {{"autopilot.yaw", 1.5},
                     {"autopilot.speed", 1.0},
                     {"autopilot.depth", 5.0},
                     {"payload.enable", true}};
  adapter->send(world);
  std::string sent = greeting;
  while (sent == greeting) {
    sent = bridge.receive();
  }
  EXPECT_EQ(sent, "v4 auv2 1.5 1 5 1");
  world.commanded = {{"autopilot.yaw", 0.75},
                     {"autopilot.depth", std::numeric_limits<double>::quiet_NaN()}};
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), "v4 auv2 0.75 0 0 0");
  world.commanded = {{"autopilot.depth", 500.0}};
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), "v4 auv2 nan 0 100 0");
  world.commanded = {};
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), greeting);
}

TEST_F(HoloOceanTest, PushesEveryProfileKeyOfAWholeDatagram) {
  Settings settings = bridge.settings();
  settings["geo_origin"] = GeoPosition2D{.latitude = 60, .longitude = 5};
  const auto adapter = meet(settings);
  world.wait(reported());
  world.forget();
  constexpr const char* kOlder = "v3 1.5 -2 3 1.25 0.75 1 0.5 0 1 0.7 2 0.1 -0.1 0.25";
  for (const std::string_view bad :
       {"", "v4 1 2 3", "v4 1 2 nan 1.5 1 1 0.5 0 1 0.7 2 0.1 0 0 0 0 0 0 0",
        "v4 1 2 3 1.5 1 7 1 0 1 0.7 2 0.1 0 0 0 0 0 0 0",
        "v4 1.5 -2 3 1.25 0.75 1 0.5 0 1 0.7 2 0.1 -0.1 0.25 1 40 -30 1.5", kOlder}) {
    bridge.reply(bad);
  }
  bridge.reply("v4 1.5 -2 3 1.25 0.75 1 0.5 0 1 0.7 2 0.1 -0.1 0.25 1 40 -30 1.5 0.5");
  const std::size_t with_the_contact = reported() + 1;
  EXPECT_EQ(world.wait(with_the_contact),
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
                {"comms.connected", true},
                {"platform.spec", marine::PlatformSpec{.type = marine::VehicleType::Underwater,
                                                       .min_speed = 0.7,
                                                       .max_speed = 2,
                                                       .yaw_rate = 0.1,
                                                       .max_depth = 100}},
                {"nav.current", marine::Velocity2D{.north = -0.1, .east = 0.25}},
                {"detector.contact",
                 marine::Contact{.id = 1,
                                 .position = marine::to_geo({.latitude = 60, .longitude = 5},
                                                            {.north = 40, .east = -30}),
                                 .course = 1.5,
                                 .speed = 0.5}}}));
}

TEST_F(HoloOceanTest, SaysOnceThatItCannotReportAContactWithoutAGeoOrigin) {
  testing::internal::CaptureStderr();
  const auto adapter = meet(bridge.settings());
  world.wait(reported() - 1);
  for (const double north : {1.0, 2.0, 3.0}) {
    bridge.reply(std::format("v4 {} 0 0 0 0 1 1 0 0 0.7 2 0.1 0 0 1 40 -30 1.5 0.5", north));
    EXPECT_TRUE(world.wait_for("nav.position", LocalPosition2D{.north = north, .east = 0}));
  }
  EXPECT_FALSE(world.wait(0).contains("detector.contact"));
  const std::string said = testing::internal::GetCapturedStderr();
  EXPECT_NE(said.find("without the setting 'geo_origin'"), std::string::npos) << said;
  EXPECT_EQ(said.find("sees a target"), said.rfind("sees a target"));
}

TEST_F(HoloOceanTest, CountsItsPositionFromItsOwnLocalOrigin) {
  const GeoPosition2D world_zero{.latitude = 60, .longitude = 5};
  Settings settings = bridge.settings();
  settings["geo_origin"] = world_zero;
  settings["local_origin"] = LocalPosition2D{.north = 50, .east = -40};
  const auto adapter = meet(settings);
  bridge.reply("v4 51.5 -42 3 1.25 0.75 1 0.5 0 1 0.7 2 0.1 0 0 1 40 -30 1.5 0.5");
  EXPECT_TRUE(world.wait_for("nav.position", LocalPosition2D{.north = 1.5, .east = -2}));
  EXPECT_TRUE(
      world.wait_for("nav.geo_position", marine::to_geo(world_zero, {.north = 51.5, .east = -42})));
  EXPECT_TRUE(world.wait_for(
      "detector.contact",
      marine::Contact{.id = 1,
                      .position = marine::to_geo(world_zero, {.north = 40, .east = -30}),
                      .course = 1.5,
                      .speed = 0.5}));
}

TEST_F(HoloOceanTest, OutlivesABridgeThatIsNotThere) {
  Settings settings = bridge.settings();
  settings["port"] = std::int64_t{1};
  const auto adapter = make(settings);
  testing::internal::CaptureStderr();
  for (int tick = 0; tick < 15; ++tick) {
    EXPECT_NO_THROW(adapter->send(world));
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
  }
  const std::string said = testing::internal::GetCapturedStderr();
  EXPECT_NE(said.find("no telemetry of auv1 from 127.0.0.1:1."), std::string::npos) << said;
  EXPECT_EQ(said.find("no telemetry"), said.rfind("no telemetry"));
}

TEST_F(HoloOceanTest, RefusesSettingsItDoesNotKnow) {
  for (const Settings& bad :
       {Settings{{"hots", "127.0.0.1"}}, Settings{{"port", std::int64_t{0}}},
        Settings{{"port", std::int64_t{65536}}}, Settings{{"port", "7500"}}, Settings{{"host", ""}},
        Settings{{"vehicle", "auv 0"}}, Settings{{"vehicle", 1.0}}, Settings{{"geo_origin", 60.0}},
        Settings{{"geo_origin", GeoPosition2D{.latitude = 90, .longitude = 0}}},
        Settings{{"local_origin", 60.0}},
        Settings{{"local_origin", LocalPosition2D{.north = 0, .east = INFINITY}}}}) {
    EXPECT_THROW(make(bad), std::invalid_argument);
  }
}

TEST_F(SurfaceHoloOceanTest, HasTheKeysOfTheMarineDomainAndNoDepth) {
  Settings settings = bridge.settings();
  settings["geo_origin"] = GeoPosition2D{.latitude = 60, .longitude = 5};
  const auto adapter = meet(settings);
  const marine::Keys platform = marine::platform();
  EXPECT_EQ(registry.ios().front().commands.size(), platform.commands.size());
  EXPECT_EQ(registry.ios().front().telemetry.size(),
            (platform + marine::detector()).telemetry.size());
  const auto heard = world.wait(platform.telemetry.size());
  EXPECT_EQ(heard.size(), platform.telemetry.size());
  for (const poseidon::Key& key : platform.telemetry) {
    EXPECT_TRUE(heard.contains(key.name)) << key.name;
  }
  const auto spec = marine::PlatformSpec{
      .type = marine::VehicleType::Surface, .min_speed = 0.7, .max_speed = 2, .yaw_rate = 0.1};
  EXPECT_EQ(heard.at("platform.spec"), Value{spec});
}

TEST_F(SurfaceHoloOceanTest, TellsTheBridgeThatItKnowsNoDepth) {
  const auto adapter = meet(bridge.settings());
  EXPECT_EQ(greeting, "v4 auv1 nan 0 - 0");
  world.commanded = {{"autopilot.yaw", 1.5}, {"autopilot.speed", 1.0}, {"payload.enable", true}};
  adapter->send(world);
  EXPECT_EQ(bridge.receive(), "v4 auv1 1.5 1 - 1");
}
struct Robot : poseidon::Mesh {
  std::vector<std::byte> next_frame() override {
    const std::scoped_lock lock{mutex};
    return next;
  }
  void hear(std::span<const std::byte> frame) override {
    const std::scoped_lock lock{mutex};
    heard.emplace_back(frame.begin(), frame.end());
    air_s.push_back(link->capacity().air_s);
    arrived.notify_all();
  }
  std::mutex mutex;
  std::condition_variable arrived;
  std::vector<std::byte> next;
  std::vector<std::vector<std::byte>> heard;
  std::vector<double> air_s;
  poseidon::Link* link = nullptr;
};

struct SoundTest : HoloOceanTest {
  std::unique_ptr<poseidon::Link> join(Settings settings) {
    settings["vehicle"] = "auv2";
    return registry.links().front().make(robot, settings);
  }
  std::string receive_after(std::string_view other) {
    std::string text{other};
    while (text == other) {
      text = bridge.receive();
    }
    return text;
  }
  static constexpr std::string_view kGreeting{"v4 auv2 modem"};
  Robot robot;
};

TEST_F(SoundTest, SpeaksOnlyInItsTurnAndHandsOnWhatItHears) {
  const auto link = join(bridge.settings());
  EXPECT_EQ(link->capacity().frame, 32);
  robot.link = link.get();
  EXPECT_EQ(bridge.receive(), kGreeting);
  EXPECT_EQ(bridge.receive(), kGreeting);
  bridge.reply("v4 modem 64 12.5");
  bridge.reply("v4 turn 7");
  for (int greeted = 0; greeted < 3; ++greeted) {
    EXPECT_EQ(bridge.receive(), kGreeting) << "a silent robot sends nothing";
  }
  EXPECT_EQ(link->capacity().frame, 64);
  EXPECT_EQ(link->capacity().turn_s, 12.5);
  {
    const std::scoped_lock lock{robot.mutex};
    robot.next = {std::byte{0}, std::byte{0x0a}, std::byte{0xff}};
  }
  bridge.reply("v4 turn 8");
  EXPECT_EQ(receive_after(kGreeting), "v4 auv2 modem 8 000aff");
  for (const std::string_view bad :
       {"v3 heard 1 00", "v4 heard 1 0", "v4 heard 1 0g", "v4 heard 1", "v4 heard -1 00",
        "v4 modem 9 1", "v4 modem 201 1", "v4 modem 64 0", "v4 turn", "v4", ""}) {
    bridge.reply(bad);
  }
  bridge.reply("v4 heard 2.75 00ff1b");
  std::unique_lock lock{robot.mutex};
  ASSERT_TRUE(robot.arrived.wait_for(lock, std::chrono::seconds{5},
                                     [this] { return !robot.heard.empty(); }));
  EXPECT_EQ(
      robot.heard,
      (std::vector<std::vector<std::byte>>{{std::byte{0}, std::byte{0xff}, std::byte{0x1b}}}));
  EXPECT_EQ(robot.air_s, std::vector{2.75});
  EXPECT_EQ(link->capacity().frame, 64);
}

TEST_F(SoundTest, SaysOnceThatNoModemAnswersAndTriesAgain) {
  for (const Settings& settings : {bridge.settings(), Settings{{"host", "no.such.host.invalid"}}}) {
    testing::internal::CaptureStderr();
    {
      const auto link = join(settings);
      std::this_thread::sleep_for(std::chrono::milliseconds{1500});
    }
    const std::string said = testing::internal::GetCapturedStderr();
    EXPECT_NE(said.find("the modem of auv2 does not answer from"), std::string::npos) << said;
    EXPECT_EQ(said.find("does not answer"), said.rfind("does not answer"));
  }
}

TEST_F(SoundTest, RefusesASettingThatIsNotOfALinkAndNoVehicle) {
  EXPECT_THROW(join({{"geo_origin", GeoPosition2D{.latitude = 60, .longitude = 5}}}),
               std::invalid_argument);
  EXPECT_THROW(join({{"rate", 100.0}}), std::invalid_argument);
  EXPECT_THROW(registry.links().front().make(robot, bridge.settings()), std::invalid_argument);
}
}  // namespace
