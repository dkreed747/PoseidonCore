#include "../src/zenoh.cpp"  // NOLINT(bugprone-suspicious-include)

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <functional>
#include <optional>
#include <span>

namespace {
using namespace std::chrono_literals;

struct Robot : poseidon::Mesh {
  Robot(std::byte called, std::size_t bytes) : name{called}, size{bytes} {}
  std::vector<std::byte> next_frame() override {
    const std::scoped_lock lock{mutex};
    asked.push_back(now());
    return std::vector(is_silent ? 0 : size, name);
  }
  void hear(std::span<const std::byte> frame) override {
    const std::scoped_lock lock{mutex};
    heard.push_back({.frame = {frame.begin(), frame.end()},
                     .air_s = link == nullptr ? 0 : link->capacity().air_s});
  }
  struct Heard {
    std::vector<std::byte> frame;
    double air_s;
  };
  std::vector<Heard> all() {
    const std::scoped_lock lock{mutex};
    return heard;
  }
  std::ptrdiff_t from(const Robot& other) {
    return std::ranges::count(all(), std::vector(other.size, other.name), &Heard::frame);
  }
  void has(const poseidon::Link* made) {
    const std::scoped_lock lock{mutex};
    link = made;
  }

  std::byte name;
  std::size_t size;
  std::mutex mutex;
  bool is_silent = false;
  const poseidon::Link* link = nullptr;
  std::vector<double> asked;
  std::vector<Heard> heard;
};

bool soon(const std::function<bool()>& met) {
  for (int tries = 0; tries < 1500 && !met(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  return met();
}

class SilentPort {
 public:
  SilentPort() : socket_{socket(AF_INET, SOCK_STREAM, 0)} {
    if (socket_ < 0) {
      throw std::runtime_error("no socket");
    }
    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof any;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto* address = reinterpret_cast<sockaddr*>(&any);
    EXPECT_EQ(bind(socket_, address, size), 0);
    EXPECT_EQ(listen(socket_, 8), 0);
    EXPECT_EQ(getsockname(socket_, address, &size), 0);
    port_ = ntohs(any.sin_port);
  }
  SilentPort(const SilentPort&) = delete;
  SilentPort& operator=(const SilentPort&) = delete;
  SilentPort(SilentPort&&) = delete;
  SilentPort& operator=(SilentPort&&) = delete;
  ~SilentPort() { close(socket_); }
  [[nodiscard]] std::string at(std::string_view protocol = "tcp") const {
    return std::format("{}/127.0.0.1:{}", protocol, port_);
  }

 private:
  int socket_;
  std::uint16_t port_ = 0;
};
std::string free_endpoint(std::string_view protocol = "tcp") { return SilentPort{}.at(protocol); }

poseidon::Settings settings(const std::string& way, const std::string& endpoint) {
  return {{way, poseidon::List{{endpoint}}}, {"every", 0.05}, {"frame", 65'536}};
}

struct ZenohLinkTest : testing::Test {
  ZenohLinkTest() { poseidon_register(registry); }
  std::unique_ptr<poseidon::Link> join(Robot& robot, const poseidon::Settings& given) const {
    return registry.links().front().make(robot, given);
  }
  poseidon::Registry registry;
  Robot one{std::byte{1}, 32};
  Robot two{std::byte{2}, 1400};
};

TEST_F(ZenohLinkTest, CarriesFramesBothWaysAndNotToItself) {
  for (const std::string_view protocol : {"tcp", "udp"}) {
    const std::string endpoint = free_endpoint(protocol);
    Robot large{std::byte{3}, 65'536};
    const auto first = join(large, settings("listen", endpoint));
    const auto second = join(two, settings("connect", endpoint));
    EXPECT_TRUE(soon([&] { return large.from(two) >= 5 && two.from(large) >= 5; })) << protocol;
    EXPECT_EQ(large.from(large), 0);
    EXPECT_EQ(large.from(two), std::ssize(large.all()));
    EXPECT_EQ(first->capacity().frame, 65'536);
    EXPECT_EQ(first->capacity().turn_s, 0.05);
  }
}

TEST_F(ZenohLinkTest, SendsNothingForASilentRobotAndGoesOnHearing) {
  one.is_silent = true;
  const std::string endpoint = free_endpoint();
  const auto first = join(one, settings("listen", endpoint));
  const auto second = join(two, settings("connect", endpoint));
  const auto turns = [this] {
    const std::scoped_lock lock{one.mutex};
    return one.asked.size();
  };
  EXPECT_TRUE(soon([&] { return turns() >= 10 && one.from(two) >= 10; }));
  {
    const std::scoped_lock both{one.mutex, two.mutex};
    EXPECT_TRUE(two.heard.empty());
    one.is_silent = false;
  }
  EXPECT_TRUE(soon([&] { return two.from(one) > 0; }));
}

TEST_F(ZenohLinkTest, OfTwoRobotsThatKnowAThirdOneHasToListen) {
  Robot three{std::byte{3}, 64};
  const std::string known = free_endpoint();
  auto both = settings("connect", known);
  both["listen"] = poseidon::List{{free_endpoint()}};
  const auto first = join(one, settings("listen", known));
  const auto second = join(two, both);
  const auto third = join(three, settings("connect", known));
  EXPECT_TRUE(soon([&] { return two.from(three) > 0 && three.from(two) > 0; }));
}

TEST_F(ZenohLinkTest, AsksAtASteadyPaceWithNobodyThere) {
  const double before = now();
  const auto link = join(one, settings("connect", free_endpoint()));
  EXPECT_LT(now() - before, 0.1);
  ASSERT_TRUE(soon([&] {
    const std::scoped_lock lock{one.mutex};
    return one.asked.size() >= 20;
  }));
  const std::scoped_lock lock{one.mutex};
  EXPECT_GE(one.asked.back() - one.asked.front(),
            0.05 * static_cast<double>(one.asked.size() - 1) * 0.99);
}

TEST_F(ZenohLinkTest, HearsARobotThatLeavesAndComesBack) {
  const std::string endpoint = free_endpoint();
  const auto stays = join(one, settings("connect", endpoint));
  for (int visit = 0; visit < 2; ++visit) {
    const auto before = one.from(two);
    const auto visits = join(two, settings("listen", endpoint));
    EXPECT_TRUE(soon([&] { return one.from(two) > before && two.from(one) > 0; }));
  }
}

TEST_F(ZenohLinkTest, WaitsForItsPort) {
  auto taken = std::make_unique<SilentPort>();
  const std::string endpoint = taken->at();
  testing::internal::CaptureStderr();
  const auto first = join(one, settings("listen", endpoint));
  std::this_thread::sleep_for(1500ms);
  const std::string said = testing::internal::GetCapturedStderr();
  const auto line = said.find("listens on [\"" + endpoint + "\"] is not open");
  EXPECT_NE(line, std::string::npos) << said;
  EXPECT_EQ(said.find("is not open", line + endpoint.size() + 30), std::string::npos) << said;
  taken.reset();
  const auto second = join(two, settings("connect", endpoint));
  EXPECT_TRUE(soon([&] { return one.from(two) > 0; }));
}

TEST_F(ZenohLinkTest, ARobotThatDoesNotAnswerHoldsUpNeitherTheOthersNorTheEnd) {
  const SilentPort silent;
  const std::string endpoint = free_endpoint();
  const auto first = join(one, settings("listen", endpoint));
  auto both = settings("connect", endpoint);
  both["connect"] = poseidon::List{{silent.at()}, {endpoint}};
  auto second = join(two, both);
  EXPECT_TRUE(soon([&] { return two.from(one) > 0; }));
  const double before = now();
  second.reset();
  EXPECT_LT(now() - before, 4);
}

TEST_F(ZenohLinkTest, SaysHowLongAFrameWasHeldBack) {
  const std::string endpoint = free_endpoint();
  const auto link = join(one, settings("listen", endpoint));
  one.has(link.get());
  auto config = zenoh::Config::create_default();
  config.insert_json5("scouting/multicast/enabled", "false");
  config.insert_json5("listen/endpoints", "[]");
  config.insert_json5("connect/endpoints", "[\"" + endpoint + "\"]");
  const auto network = zenoh::Session::open(std::move(config));
  const auto put = [&](const std::string& who, std::optional<zenoh::Bytes> stamp, std::byte name) {
    zenoh::Session::PutOptions options;
    options.attachment = std::move(stamp);
    network.put(zenoh::KeyExpr{"team/link/" + who},
                std::vector<std::uint8_t>{std::to_integer<std::uint8_t>(name)}, std::move(options));
  };
  const auto send = [&](const std::string& who, double sent, std::byte name) {
    put(who, zenoh::ext::serialize(Stamp{sent, 0.05}), name);
  };
  const auto air = [&](std::byte name) -> std::optional<double> {
    for (const Robot::Heard& each : one.all()) {
      if (each.frame == std::vector{name}) {
        return each.air_s;
      }
    }
    return std::nullopt;
  };
  constexpr double kItsClock = 1e6;
  ASSERT_TRUE(soon([&] {
    send("a", now() + kItsClock, std::byte{10});
    return air(std::byte{10}).has_value();
  }));
  put("a", std::nullopt, std::byte{11});
  put("a", zenoh::Bytes{"no stamp"}, std::byte{11});
  put("a", zenoh::ext::serialize(Stamp{now(), -1}), std::byte{11});
  send("a", 1e308, std::byte{11});
  send("a", std::nan(""), std::byte{11});
  send("a", now() + kItsClock - 5, std::byte{12});
  send("a", now() + kItsClock, std::byte{13});
  send("b", now() - 5, std::byte{14});
  ASSERT_TRUE(soon([&] { return air(std::byte{14}).has_value(); }));
  EXPECT_FALSE(air(std::byte{11}));
  EXPECT_NEAR(air(std::byte{10}).value_or(-1), 0.01, 0.001);
  EXPECT_NEAR(air(std::byte{12}).value_or(-1), 5, 0.5);
  EXPECT_LT(air(std::byte{13}).value_or(-1), 0.5);
  EXPECT_LT(air(std::byte{14}).value_or(-1), 0.5);
  one.has(nullptr);
}

TEST_F(ZenohLinkTest, RefusesASettingItCannotUse) {
  const auto refusal = [this](poseidon::Settings given, const std::string& name,
                              const poseidon::Value& value) -> std::string {
    given[name] = value;
    try {
      join(one, given);
    } catch (const std::invalid_argument& error) {
      return error.what();
    }
    return "";
  };
  const auto good = settings("listen", "tcp/127.0.0.1:1");
  for (const std::string bad :
       {"", "7448", "tcp/127.0.0.1", "127.0.0.1:7448", "ws/127.0.0.1:7448", "tcp/a\"b:1",
        "tcp/0.0.0.0:99999", "tcp/0.0.0.0:0", "udp/auv1.local:7448"}) {
    EXPECT_NE(refusal(good, "connect", poseidon::List{{bad}}).find("'connect' has '" + bad + "'"),
              std::string::npos)
        << bad;
  }
  EXPECT_NE(refusal({}, "every", 1.0).find("needs 'listen' or 'connect'"), std::string::npos);
  EXPECT_EQ(refusal(good, "frame", 31), "'frame' is 31, not from 32 to 65536");
  EXPECT_EQ(refusal(good, "every", 0.0), "'every' is 0, not from 0.05 to 60");
  EXPECT_EQ(refusal(good, "every", 61.0), "'every' is 61, not from 0.05 to 60");
  EXPECT_NE(refusal(good, "medium", "/tmp/rf"), "");
}

TEST_F(ZenohLinkTest, ItsTurnsAreThoseOfTheRobotThatSpeaksLeast) {
  const std::string endpoint = free_endpoint();
  auto seldom = settings("connect", endpoint);
  seldom["every"] = 2.0;
  const auto first = join(one, settings("listen", endpoint));
  EXPECT_EQ(first->capacity().turn_s, 0.05);
  const auto second = join(two, seldom);
  EXPECT_TRUE(soon([&] { return first->capacity().turn_s == 2; }));
  EXPECT_EQ(second->capacity().turn_s, 2);
}

TEST(Senders, TwoClocksThatDriftApartDoNotMakeFramesLate) {
  Senders senders;
  double latest = 0;
  constexpr int kInADay = 8640;
  for (int frame = 0; frame < kInADay; ++frame) {
    const double sent = 10.0 * frame;
    latest = std::max(latest, senders.held_back("a", {sent, 10}, sent * 1.0001));
  }
  EXPECT_LT(latest, 0.01);
}

TEST(Senders, KeepsAsManyAsThereCanBeRobots) {
  Senders senders;
  senders.held_back("first", {0, 1}, 0);
  for (int other = 0; other < 253; ++other) {
    senders.held_back(std::to_string(other), {0, 1}, 1);
  }
  EXPECT_NEAR(senders.held_back("first", {2, 1}, 7), 5, 0.01);
  senders.held_back("one more", {0, 2}, 8);
  EXPECT_EQ(senders.held_back("0", {2, 1}, 8), 0);
  EXPECT_NEAR(senders.held_back("first", {3, 1}, 8), 5, 0.01);
}

TEST(Senders, ForgetsWhoIsGoneAndNotWhoSpeaksSeldom) {
  Senders senders;
  senders.held_back("gone", {0, 0.5}, 0);
  senders.held_back("seldom", {0, 60}, 0);
  EXPECT_NEAR(senders.held_back("seldom", {100, 60}, 105), 5, 0.1);
  EXPECT_EQ(senders.longest_turn(), 60);
  EXPECT_EQ(senders.held_back("gone", {100, 0.5}, 105), 0);
}
}  // namespace
