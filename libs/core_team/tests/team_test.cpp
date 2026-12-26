#include "poseidon/core/team/team.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/team/frame.hpp"

namespace {
using namespace poseidon;

struct Wire : Link {
  Wire(Mesh& core, Settings settings) : mesh{&core}, given{std::move(settings)} {}
  [[nodiscard]] Capacity capacity() const override { return can; }
  Mesh* mesh;
  Settings given;
  static inline Capacity can;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
};

struct TeamTest : testing::Test {
  TeamTest() {
    Wire::can = {.frame = 1400, .turn_s = 1, .air_s = 0};
    registry.add(LinkManifest{
        .name = "wire", .description = "", .make = [this](Mesh& mesh, const Settings& settings) {
          auto made = std::make_unique<Wire>(mesh, settings);
          wires.push_back(made.get());
          return made;
        }});
  }
  std::unique_ptr<Team> make(const Settings& links, std::uint8_t number = 1) {
    auto team = make_mute(links, number);
    team->tell_silence(std::nullopt);
    return team;
  }
  std::unique_ptr<Team> make_mute(const Settings& links, std::uint8_t number) {
    return std::make_unique<Team>(
        registry, links,
        team::Self{.number = number,
                   .id = Id{.bytes = {number}},
                   .name = "auv" + std::to_string(number),
                   .operators = {}},
        [this](const std::string& line) { log.push_back(line); }, [this] { return now; });
  }
  void share_a_level() {
    registry.add(IoManifest{.name = "fake",
                            .description = "",
                            .telemetry = {shared(telemetry("example.level", Type::Float, ""), 5)},
                            .commands = {},
                            .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                              return std::make_unique<Io>();
                            }});
  }
  std::string refusal(const Settings& links) {
    try {
      make(links);
    } catch (const std::invalid_argument& error) {
      return error.what();
    }
    return "";
  }
  double now = 0;
  Registry registry;
  std::vector<Wire*> wires;
  std::vector<std::string> log;
};

struct Busy : Link {
  explicit Busy(Mesh& core) {
    for (std::jthread& thread : threads) {
      thread = std::jthread{[&core](const std::stop_token& stop) {
        for (std::uint8_t count = 0; !stop.stop_requested(); ++count) {
          static_cast<void>(core.next_frame());
          core.hear(team::encode(team::Frame{.sender = 2, .count = count, .items = {}}));
        }
      }};
    }
  }
  [[nodiscard]] Capacity capacity() const override {
    return {.frame = 32, .turn_s = 1, .air_s = 0};
  }
  std::array<std::jthread, 2> threads;
};
const Value kWire = Record{{"type", "wire"}};

TEST_F(TeamTest, MakesEveryEntryWithItsOwnSettings) {
  const auto team = make({{"rf", Record{{"type", "wire"}, {"rate", 5}}}, {"sound", kWire}});
  ASSERT_EQ(wires.size(), 2);
  EXPECT_EQ(wires[0]->given, (Settings{{"rate", 5}}));
  EXPECT_EQ(wires[1]->given, Settings{});
  EXPECT_THROW(static_cast<void>(team->heard("radio")), std::out_of_range);
}

TEST_F(TeamTest, HearsARobotOverTheLinkItSpeaksOn) {
  const auto one = make({{"rf", kWire}, {"sound", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  wires[0]->mesh->hear(wires[2]->mesh->next_frame());
  wires[0]->mesh->hear(wires[2]->mesh->next_frame());
  EXPECT_EQ(one->heard("rf").size(), 1);
  EXPECT_TRUE(one->heard("rf").contains(2));
  EXPECT_TRUE(one->heard("sound").empty());
  EXPECT_EQ(log, (std::vector<std::string>{"link rf: hears robot 2", "robot 2 is auv2"}));
}

TEST_F(TeamTest, EachIsReachedOverTheLinkTheOtherHearsItOn) {
  const auto one = make({{"rf", kWire}, {"sound", kWire}});
  const auto two = make({{"rf", kWire}, {"sound", kWire}}, 2);
  const auto cross = [this] {
    wires[2]->mesh->hear(wires[0]->mesh->next_frame());
    wires[1]->mesh->hear(wires[3]->mesh->next_frame());
  };
  cross();
  cross();
  EXPECT_TRUE(std::ranges::contains(log, "robot 1 is reached directly"));
  EXPECT_TRUE(std::ranges::contains(log, "robot 2 is reached directly"));
  const auto said = team::decode(wires[1]->mesh->next_frame()).value_or(team::Frame{});
  EXPECT_EQ(said.link, 1);
  const auto beacon = std::ranges::find_if(said.items, [](const auto& item) {
    const auto& whose = std::get<team::ValueId>(item.id);
    return whose.topic == team::kBeaconTopic && whose.source == 1;
  });
  ASSERT_NE(beacon, said.items.end());
  const auto told = team::decode_beacon(beacon->content).value_or(team::Beacon{});
  EXPECT_EQ(told.hears.at(2).link, 1);
}

TEST_F(TeamTest, AValueCrossesALinkWithItsTimeOnTheWay) {
  share_a_level();
  Wire::can.air_s = 60;
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  two->tell_role("scout");
  two->tell("example.level", 7.0);
  wires[0]->mesh->hear(wires[1]->mesh->next_frame());
  const auto all = one->last_of({.role = "scout", .key = "example.level"});
  ASSERT_EQ(all.size(), 1);
  EXPECT_EQ(all[0].value->as<double>(), 7);
  EXPECT_NEAR(all[0].written, now - 60, 1);
}

TEST_F(TeamTest, SaysOnceWhatItCannotUse) {
  const auto one = make({{"rf", kWire}});
  wires[0]->mesh->hear(wires[0]->mesh->next_frame());
  wires[0]->mesh->hear(std::vector<std::byte>(9));
  const auto huge = team::encode(team::Frame{
      .sender = 3,
      .count = 1,
      .items = {{.id = team::ValueId{.source = 3}, .part = {}, .content = team::Bytes(65'536)}}});
  wires[0]->mesh->hear(huge);
  wires[0]->mesh->hear(wires[0]->mesh->next_frame());
  EXPECT_TRUE(one->heard("rf").empty());
  EXPECT_EQ(log,
            (std::vector<std::string>{"link rf: hears itself, or another robot with its number 1",
                                      "link rf: got 9 bytes that are no frame of this version"}));
}

TEST_F(TeamTest, NamesEachOtherVersionOnceAlsoAfterNoise) {
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  constexpr std::byte kSecondLink{0x40};
  auto newer = wires[1]->mesh->next_frame();
  newer.at(0) = std::byte{team::kVersion + 1} | kSecondLink;
  const std::vector<std::byte> noise(newer.size(), std::byte{37});
  wires[0]->mesh->hear(std::vector<std::byte>(9));
  for (const auto& bytes : {noise, newer, noise, newer}) {
    wires[0]->mesh->hear(bytes);
  }
  EXPECT_TRUE(one->heard("rf").empty());
  const auto line = [&](int version) {
    return std::format(
        "link rf: got {} bytes that are noise, or a frame of version {} from a robot with another "
        "release of Poseidon: this one has version {}, and all robots of a team need the same",
        newer.size(), version, team::kVersion);
  };
  EXPECT_EQ(log, (std::vector<std::string>{"link rf: got 9 bytes that are no frame of this version",
                                           line(37), line(team::kVersion + 1)}));
}

TEST_F(TeamTest, ARobotThatWasLostComesBackWithItsLossAndASilentLinkIsNoticed) {
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  for (int frame = 0; frame < 100; ++frame) {
    now += 1;
    static_cast<void>(wires[1]->mesh->next_frame());
    wires[0]->mesh->hear(wires[1]->mesh->next_frame());
    one->look_for_lost();
  }
  const double before = one->heard("rf").at(2).loss();
  now += 60;
  one->look_for_lost();
  one->look_for_lost();
  EXPECT_TRUE(one->heard("rf").empty());
  wires[0]->mesh->hear(wires[1]->mesh->next_frame());
  EXPECT_NEAR(one->heard("rf").at(2).loss(), before, 0.1);
  EXPECT_EQ(log, (std::vector<std::string>{"link rf: hears robot 2", "robot 2 is auv2",
                                           "link rf: no longer hears robot 2",
                                           "link rf: hears robot 2"}));
}

TEST_F(TeamTest, NoLinkSpeaksBeforeTheCoreHasSaidWhetherTheRobotIsSilent) {
  const auto team = make_mute({{"rf", kWire}}, 1);
  EXPECT_TRUE(wires[0]->mesh->next_frame().empty());
  team->tell_silence(now + 100);
  EXPECT_FALSE(wires[0]->mesh->next_frame().empty());
  EXPECT_TRUE(wires[0]->mesh->next_frame().empty());
}

struct Closing : Link {
  Closing(Mesh& mesh, std::size_t& bytes) : core{&mesh}, last{&bytes} {}
  Closing(const Closing&) = delete;
  Closing& operator=(const Closing&) = delete;
  Closing(Closing&&) = delete;
  Closing& operator=(Closing&&) = delete;
  ~Closing() override { *last = core->next_frame().size(); }
  [[nodiscard]] Capacity capacity() const override {
    return {.frame = 32, .turn_s = 1, .air_s = 0};
  }
  Mesh* core;
  std::size_t* last;
};

TEST_F(TeamTest, ALinkThatIsClosedGetsNoFrame) {
  std::size_t bytes = 1;
  registry.add(LinkManifest{.name = "closing",
                            .description = "",
                            .make = [&bytes](Mesh& mesh, const Settings& /*settings*/) {
                              return std::make_unique<Closing>(mesh, bytes);
                            }});
  make({{"rf", Record{{"type", "closing"}}}}).reset();
  EXPECT_EQ(bytes, 0);
}

TEST_F(TeamTest, ASilentRobotGivesItsLinksNothingAndIsNotLost) {
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  const auto turn = [&] {
    now += 1;
    wires[1]->mesh->hear(wires[0]->mesh->next_frame());
    const auto frame = wires[1]->mesh->next_frame();
    if (!frame.empty()) {
      wires[0]->mesh->hear(frame);
    }
    one->look_for_lost();
    two->look_for_lost();
    return frame.size();
  };
  turn();
  turn();
  two->tell_silence(now + 100);
  EXPECT_GT(turn(), 0);
  for (int silent = 0; silent < 90; ++silent) {
    EXPECT_EQ(turn(), 0);
  }
  EXPECT_TRUE(one->heard("rf").contains(2) && one->peers().at(0).path);
  EXPECT_TRUE(two->heard("rf").contains(1));
  two->tell_silence(std::nullopt);
  EXPECT_GT(turn(), 0);
  EXPECT_EQ(one->heard("rf").at(2).loss(), 0);
  EXPECT_EQ(std::ranges::count(log, "link rf: no longer hears robot 2"), 0);
}

TEST_F(TeamTest, ARobotIsOutOfReachAlsoWhereTheLinkNeverAsksForAFrameAgain) {
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  for (int turn = 0; turn < 2; ++turn) {
    wires[1]->mesh->hear(wires[0]->mesh->next_frame());
    wires[0]->mesh->hear(wires[1]->mesh->next_frame());
  }
  EXPECT_TRUE(std::ranges::contains(log, "robot 2 is reached directly"));
  now += 60;
  one->look_for_lost();
  EXPECT_EQ(log.back(), "robot 2 is out of reach");
}

TEST_F(TeamTest, ARobotThatSendsWithoutEndIsHeardOnlyInPart) {
  share_a_level();
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  two->tell_role("scout");
  const auto level = [&one] {
    return one->last_of({.role = "scout", .key = "example.level"}).at(0).value->as<double>();
  };
  two->tell("example.level", 7.0);
  for (int frame = 0; frame < 1000; ++frame) {
    wires[0]->mesh->hear(wires[1]->mesh->next_frame());
  }
  EXPECT_EQ(log.back(),
            "link rf: robot 2 sends far more frames than the link has turns, so some are dropped");
  EXPECT_EQ(log.size(), 3);
  two->tell("example.level", 8.0);
  wires[0]->mesh->hear(wires[1]->mesh->next_frame());
  EXPECT_EQ(level(), 7);
  now += 1;
  wires[0]->mesh->hear(wires[1]->mesh->next_frame());
  EXPECT_EQ(level(), 8);
}

TEST_F(TeamTest, ALinkCallsFromAnyThreadUntilItIsGone) {
  registry.add(LinkManifest{
      .name = "busy", .description = "", .make = [](Mesh& mesh, const Settings& /*settings*/) {
        return std::make_unique<Busy>(mesh);
      }});
  const auto team = make({{"rf", Record{{"type", "busy"}}}});
  while (team->heard("rf").empty()) {
    std::this_thread::yield();
  }
  for (int look = 0; look < 1000; ++look) {
    EXPECT_EQ(team->heard("rf").size(), 1);
  }
}

TEST_F(TeamTest, NamesTheEntryItCannotMake) {
  EXPECT_EQ(refusal({{"rf", Record{{"type", "laser"}}}}),
            "link 'rf': needs a 'type' that a plugin has: wire");
  EXPECT_EQ(refusal({{"rf", 5}}), "link 'rf': needs a 'type' that a plugin has: wire");
  EXPECT_EQ(refusal({{"rf", Record{{"type", "wire"}, {"type", "laser"}}}}),
            "link 'rf': has 'type' twice");
  Wire::can.frame = 65'537;
  EXPECT_TRUE(refusal({{"rf", kWire}}).contains("carries 65537 bytes"));
  Wire::can.frame = 31;
  EXPECT_EQ(refusal({{"rf", kWire}}),
            "link 'rf': carries 31 bytes in a frame, not from 32 to 65536");
  Wire::can = {.frame = 32, .turn_s = 0, .air_s = 0};
  EXPECT_TRUE(refusal({{"rf", kWire}}).contains("how long its turns"));
}
}  // namespace
