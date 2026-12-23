#include "sim/link.hpp"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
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

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;
using poseidon::Settings;

// Stands in for the Core: speaks full frames that begin with its name, and keeps what it hears.
struct Robot : poseidon::Mesh {
  Robot(std::byte called, std::size_t bytes) : name{called}, size{bytes} {}
  std::vector<std::byte> next_frame() override {
    const std::scoped_lock lock{mutex};
    asked.push_back(Clock::now());
    return std::vector(size, name);
  }
  void hear(std::span<const std::byte> frame) override {
    const std::scoped_lock lock{mutex};
    if (frame.size() == size) {
      heard.push_back({.from = frame.front(), .at = Clock::now()});
    }
  }
  struct Heard {
    std::byte from;
    Clock::time_point at;
  };
  std::vector<Heard> all() {
    const std::scoped_lock lock{mutex};
    return heard;
  }
  std::ptrdiff_t from(std::byte who) { return std::ranges::count(all(), who, &Heard::from); }

  std::byte name;
  std::size_t size;
  std::mutex mutex;
  std::vector<Clock::time_point> asked;
  std::vector<Heard> heard;
};

// Whether it comes true within ten seconds.
bool soon(const std::function<bool()>& met) {
  for (int tries = 0; tries < 1000 && !met(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  return met();
}

// A socket whose program is gone.
void leave_socket(const std::string& path) {
  sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
  std::ranges::copy(path, std::begin(address.sun_path));
  const int killed = socket(AF_UNIX, SOCK_DGRAM, 0);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): how sockets take an address.
  ASSERT_EQ(bind(killed, reinterpret_cast<const sockaddr*>(&address), sizeof address), 0);
  close(killed);
}

struct LinkTest : testing::Test {
  LinkTest() {
    std::filesystem::remove_all(medium);
    sim::add_link(registry);
  }
  std::unique_ptr<poseidon::Link> join(Robot& robot, Settings more = {}) {
    more.emplace("medium", medium);
    more.emplace("frame", static_cast<std::int64_t>(robot.size));
    more.emplace("every", 0.02);
    return registry.links().front().make(robot, more);
  }
  std::string medium =
      testing::TempDir() + testing::UnitTest::GetInstance()->current_test_info()->name();
  poseidon::Registry registry;
  Robot one{std::byte{1}, 100};
  Robot two{std::byte{2}, 100};
};

TEST_F(LinkTest, CarriesFramesBothWaysAndNoMoreBytesThanItsRate) {
  const Settings slow{{"rate", 8000}};  // 100 bytes are 0.1 s
  const auto first = join(one, slow);
  const auto second = join(two, slow);
  EXPECT_DOUBLE_EQ(first->capacity().air_s, 0.1);
  EXPECT_DOUBLE_EQ(first->capacity().turn_s, 0.1);
  ASSERT_TRUE(soon([this] { return one.from(two.name) >= 10 && two.from(one.name) >= 10; }));
  const std::scoped_lock lock{one.mutex};
  // By the clock of the turns, since a busy machine may deliver two at once.
  const double took = Seconds{one.asked.back() - one.asked.front()}.count();
  EXPECT_LE(static_cast<double>(one.asked.size() - 1) * 100, (took * 1000) + 100);
  EXPECT_EQ(std::ranges::count(one.heard, one.name, &Robot::Heard::from), 0);  // not itself
  // And no fewer: it misses no turn, but for those a busy machine takes.
  std::vector<double> apart;
  for (std::size_t each = 1; each < one.asked.size(); ++each) {
    apart.push_back(Seconds{one.asked[each] - one.asked[each - 1]}.count());
  }
  std::ranges::sort(apart);
  EXPECT_NEAR(apart[apart.size() / 2], first->capacity().turn_s, 0.02);
}

TEST_F(LinkTest, AFrameArrivesAfterItsTimeOnTheWay) {
  const auto first = join(one, {{"delay", 0.2}});
  const auto second = join(two);
  ASSERT_TRUE(soon([this] { return two.from(one.name) >= 1; }));
  const std::scoped_lock lock{one.mutex};
  EXPECT_GE(Seconds{two.all().front().at - one.asked.front()}.count(), 0.2);
}

TEST_F(LinkTest, LinksThatTakeTurnsDoNotSpeakAtOnce) {
  const auto first = join(one, {{"turns", 2}, {"turn", 1}, {"rate", 16'000}});
  const auto second = join(two, {{"turns", 2}, {"turn", 2}, {"rate", 16'000}});
  EXPECT_DOUBLE_EQ(first->capacity().turn_s, 0.1);  // two frames of 0.05 s
  ASSERT_TRUE(soon([this] { return one.from(two.name) >= 5 && two.from(one.name) >= 5; }));
  // Each asks at the start of its own half of the cycle. A busy machine may wake one late.
  const auto phase = [](Robot& robot) {
    const std::scoped_lock lock{robot.mutex};
    std::vector<double> all(robot.asked.size());
    std::ranges::transform(robot.asked, all.begin(), [](Clock::time_point when) {
      return std::fmod(Seconds{when.time_since_epoch()}.count(), 0.1);
    });
    std::ranges::sort(all);
    return all[all.size() / 2];
  };
  EXPECT_LT(phase(one), 0.04);
  EXPECT_GE(phase(two), 0.05);
}

TEST_F(LinkTest, LosesWhatItIsToldTo) {
  const auto first = join(one, {{"loss", 1}});
  const auto second = join(two);
  ASSERT_TRUE(soon([this] { return two.from(one.name) >= 10; }));
  EXPECT_TRUE(one.all().empty());  // the loss is the hearer's
}

TEST_F(LinkTest, DoesNotHearAFrameLargerThanItsOwn) {
  Robot small{std::byte{3}, 32};
  const auto first = join(one);
  const auto second = join(two);
  const auto third = join(small);
  ASSERT_TRUE(soon([this] { return two.from(one.name) >= 5; }));
  EXPECT_TRUE(small.all().empty());  // it keeps any of 32 bytes, so a cut one too
}

TEST_F(LinkTest, AnotherLinkMayBeKilledAndComeBack) {
  const auto first = join(one);
  const std::string file = medium + "/yours.link";
  std::ofstream{file} << "keep";
  const std::string stranger = medium + "/my-daemon-socket";  // dead, but not a link's
  leave_socket(stranger);
  const std::string too_long = medium + "/" + std::string(100, 'x') + ".link";  // for an address
  leave_socket(medium + "/short");
  std::filesystem::rename(medium + "/short", too_long);
  const std::string left = medium + "/0123456789abcdef.link";  // what a killed Core leaves
  leave_socket(left);
  EXPECT_TRUE(soon([&] { return !std::filesystem::exists(left); }));
  for (int visit = 0; visit < 2; ++visit) {
    const auto before = one.from(two.name);
    const auto second = join(two);
    EXPECT_TRUE(soon([&] { return one.from(two.name) > before; }));
  }
  EXPECT_TRUE(std::filesystem::exists(file));
  EXPECT_TRUE(std::filesystem::exists(stranger));
  EXPECT_TRUE(std::filesystem::exists(too_long));
  const auto asked = one.from(two.name);
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(one.from(two.name), asked);
}

TEST_F(LinkTest, SaysSoWhenItsRangeCannotWork) {
  const auto said = [this](const Settings& more) {
    testing::internal::CaptureStderr();
    join(one, more);
    return testing::internal::GetCapturedStderr();
  };
  sim::vehicle_is_at({});
  EXPECT_NE(said({{"range", 1000.0}}).find("hears everybody"), std::string::npos);
  EXPECT_EQ(said({}), "");
  sim::vehicle_is_at({.latitude = 60, .longitude = 5});
  EXPECT_EQ(said({{"range", 1000.0}}), "");
}

// A second copy of the plugin is a second vehicle, with a place of its own.
TEST_F(LinkTest, HearsNobodyOutOfItsRange) {
  poseidon::Registry other;
  ASSERT_EQ(poseidon::load_plugins(SURFACE_DIR, other), std::vector<std::string>{});
  struct Nowhere : poseidon::Ingest {
    void push(std::string_view /*key*/, poseidon::Value /*value*/) override {}
  } nowhere;
  const auto place = [&](double north) {  // where the second is
    return other.ios().front().make(
        nowhere, {{"start", marine::LocalPosition2D{.north = north, .east = 0}},
                  {"geo_origin", marine::GeoPosition2D{.latitude = 60, .longitude = 5}}});
  };
  sim::vehicle_is_at(marine::to_geo({.latitude = 60, .longitude = 5}, {.north = 0, .east = 600}));
  const auto vehicle = place(900);  // 1082 m away
  const Settings reach{{"medium", medium}, {"frame", 100}, {"every", 0.02}, {"range", 1000.0}};
  const auto first = registry.links().front().make(one, reach);
  const auto second = other.links().front().make(two, reach);
  std::this_thread::sleep_for(200ms);
  EXPECT_TRUE(one.all().empty());
  EXPECT_TRUE(two.all().empty());
  const auto nearer = place(700);  // 922 m
  EXPECT_TRUE(soon([this] { return one.from(two.name) > 0 && two.from(one.name) > 0; }));
  // One that does not say where it is hears everybody, and everybody hears it.
  const auto far = place(900);
  sim::vehicle_is_at({});
  const auto before = std::pair{one.from(two.name), two.from(one.name)};
  EXPECT_TRUE(soon([&] {
    return one.from(two.name) > before.first + 5 && two.from(one.name) > before.second + 5;
  }));
}

TEST_F(LinkTest, RefusesASettingItCannotUse) {
  for (const Settings& bad :
       {Settings{{"rate", 0}}, Settings{{"loss", 1.5}}, Settings{{"turn", 2}},
        Settings{{"delay", -1}}, Settings{{"rang", 5}}, Settings{{"medium", ""}},
        Settings{{"medium", "~/rf"}}, Settings{{"medium", medium + std::string(100, 'x')}}}) {
    EXPECT_THROW(join(one, bad), std::invalid_argument) << bad.begin()->first;
  }
  try {
    join(one, {{"turns", 2}, {"turn", 3}});
    ADD_FAILURE() << "not refused";
  } catch (const std::invalid_argument& error) {
    EXPECT_EQ(std::string_view{error.what()}, "'turn' is 3, not from 1 to 2");
  }
}
}  // namespace
