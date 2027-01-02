#include "poseidon/core/team/roster.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {
using namespace poseidon;

constexpr std::size_t kRoom = 1400;

Registry sharing(const std::vector<Key>& keys) {
  Registry registry;
  registry.add(IoManifest{.name = "fake",
                          .description = "",
                          .telemetry = keys,
                          .commands = {},
                          .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
                            return std::make_unique<Io>();
                          }});
  return registry;
}
Key level(double max_age_s = 5) {
  return shared(telemetry("example.level", Type::Float, "", 1), max_age_s);
}

std::vector<Key> five(const Type& type) {
  std::vector<Key> keys;
  for (const std::string name : {"a", "b", "c", "d", "e"}) {
    keys.push_back(shared(telemetry(name, type, ""), 1000));
  }
  return keys;
}

struct Robot {
  Robot(std::uint8_t number, const std::vector<Key>& keys, std::uint8_t ident = 0,
        std::uint8_t run = 0, team::Operators operators = {})
      : number{number},
        roster{sharing(keys),
               {.number = number,
                .id = {.bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, number, ident}},
                .name = "auv" + std::to_string(number),
                .run = run,
                .operators = std::move(operators)},
               [this](const std::string& line) { log.push_back(line); }} {}
  team::Frame speak(double now, std::size_t room = kRoom) {
    return {.sender = number,
            .count = 0,
            .items = roster.next_items(now, {0}, room).value_or(std::vector<team::Item>{})};
  }
  std::vector<std::uint8_t> values_sent(double now, std::size_t room = kRoom) {
    std::vector<std::uint8_t> topics;
    for (const team::Item& item : speak(now, room).items) {
      const auto& whose = std::get<team::ValueId>(item.id);
      if (whose.topic >= team::kFirstShared) {
        topics.push_back(whose.topic);
      }
    }
    return topics;
  }
  std::vector<team::Heard> last() {
    return roster.last_of({.role = "scout", .key = "example.level"});
  }
  std::vector<double> scouts() {
    std::vector<double> values;
    for (const team::Heard& heard : last()) {
      values.push_back(heard.value->as<double>());
    }
    return values;
  }
  std::uint8_t number;
  std::vector<std::string> log;
  team::Roster roster;
};

struct ScoutAndReader : testing::Test {
  ScoutAndReader() {
    scout.roster.set_role("scout");
    scout.roster.tell("example.level", 7.0, 0);
  }
  Robot scout{1, {level()}};
  Robot reader{2, {level()}};
};

TEST(Roster, AValueIsReadByTheRoleOfItsRobotWithItsAge) {
  Robot scout{1, {telemetry("example.own", Type::Float, ""), level()}};
  Robot chaser{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.own", 1.0, 0);
  scout.roster.tell("example.level", 7.0, 10);
  chaser.roster.hear(scout.speak(12), 100);
  const auto all = chaser.roster.last_of({.role = "scout", .key = "example.level"});
  ASSERT_EQ(all.size(), 1);
  EXPECT_EQ(all[0].value->as<double>(), 7);
  EXPECT_EQ(all[0].source, (Id{.bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}));
  EXPECT_NEAR(all[0].written, 98, 0.1);
  EXPECT_TRUE(chaser.roster.last_of({.role = "tender", .key = "example.level"}).empty());
  EXPECT_TRUE(chaser.roster.last_of({.role = "scout", .key = "example.own"}).empty());
  EXPECT_EQ(chaser.log.front(), "robot 1 is auv1, with the role scout");
}

TEST(Roster, ARoleThatNoRobotHasIsLoggedWithTheRolesThatWereHeard) {
  Robot one{1, {level()}};
  Robot two{2, {level()}};
  Robot reader{3, {level()}};
  const auto look = [&reader] {
    return reader.roster.last_of({.role = "skout", .key = "example.level"}).size();
  };
  EXPECT_EQ(look() + look(), 0);
  one.roster.set_role("scout");
  reader.roster.hear(one.speak(0), 0);
  reader.roster.hear(two.speak(0), 0);
  EXPECT_EQ(look() + look(), 0);
  std::erase_if(reader.log, [](const std::string& line) { return !line.starts_with("no robot"); });
  EXPECT_EQ(reader.log,
            (std::vector<std::string>{
                "no robot has the role 'skout'. Heard so far: none",
                "no robot has the role 'skout'. Heard so far: auv1 (scout), auv2 (no role)"}));
}

TEST(Roster, ARobotWithTheRoleThatDoesNotShareTheKeyIsNamedOnce) {
  Robot scout{1, {telemetry("example.level", Type::Float, "")}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  reader.roster.hear(scout.speak(0), 0);
  for (int look = 0; look < 2; ++look) {
    EXPECT_TRUE(reader.scouts().empty());
  }
  EXPECT_EQ(reader.log.back(), "auv1 has the role 'scout' and does not share 'example.level'");
  EXPECT_EQ(reader.log.size(), 2);
}

TEST(Roster, EveryRobotWithARoleHasItsOwnLastValue) {
  Robot one{1, {level()}};
  Robot two{2, {level()}};
  Robot reader{3, {level()}};
  for (Robot* robot : {&one, &two}) {
    robot->roster.set_role("scout");
    robot->roster.tell("example.level", static_cast<double>(robot->number), 0);
    reader.roster.hear(robot->speak(0), 0);
  }
  EXPECT_EQ(reader.scouts(), (std::vector<double>{1, 2}));
  two.roster.set_role("");
  reader.roster.hear(two.speak(0), 0);
  EXPECT_EQ(reader.scouts(), std::vector<double>{1});
}

TEST_F(ScoutAndReader, AValuePastItsMaxAgeIsNotSentAndTheLastOneStaysWithItsAge) {
  EXPECT_EQ(scout.speak(5).items.size(), 4);
  EXPECT_EQ(scout.speak(5.1).items.size(), 3);
  reader.roster.hear(scout.speak(0), 0);
  EXPECT_NEAR(reader.last().at(0).written, 0, 0.1);
}

TEST_F(ScoutAndReader, TheListOfTopicsHasTheMaxAgeForTheOtherRobots) {
  const auto items = scout.speak(0).items;
  const auto list = std::ranges::find_if(items, [](const team::Item& item) {
    return std::get<team::ValueId>(item.id).topic == team::kTopicsTopic;
  });
  ASSERT_NE(list, items.end());
  const auto topics = team::decode_topics(list->content).value_or(std::vector<team::Topic>{});
  ASSERT_EQ(topics.size(), 1);
  EXPECT_EQ(topics[0].max_age, team::code_limit(5));
}

TEST(Roster, AKeyOfAnotherTypeIsSaidOnceAndNotRead) {
  Robot scout{1, {shared(telemetry("example.level", Type::Int, ""), 5)}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.level", std::int64_t{7}, 0);
  reader.roster.hear(scout.speak(0), 0);
  reader.roster.hear(scout.speak(0), 0);
  EXPECT_TRUE(reader.scouts().empty());
  EXPECT_EQ(
      std::ranges::count(
          reader.log, "robot 1 has another type for 'example.level', so its values are not read"),
      1);
}

TEST_F(ScoutAndReader, AnotherRobotUnderTheSameNumberStartsWithNothing) {
  reader.roster.hear(scout.speak(0), 0);
  Robot other{1, {level()}, 9};
  other.roster.set_role("scout");
  reader.roster.hear(other.speak(2), 2);
  EXPECT_TRUE(reader.scouts().empty());
}

TEST(Roster, WhatDoesNotFitOneFrameTakesTurns) {
  const std::vector<Key> keys = five(Type::Float);
  Robot scout{1, keys};
  Robot reader{2, keys};
  scout.roster.set_role("scout");
  for (const Key& key : keys) {
    scout.roster.tell(key.name, 7.0, 0);
  }
  constexpr std::size_t kSmall = 60;
  for (int turn = 0; turn < 6; ++turn) {
    reader.roster.hear(scout.speak(0, kSmall), 0);
  }
  for (const Key& key : keys) {
    EXPECT_EQ(reader.roster.last_of({.role = "scout", .key = key.name}).size(), 1) << key.name;
  }
}

TEST(Roster, OneFrameInFourLeadsWithABeaconHoweverMuchThereIsToSay) {
  const std::vector<Key> keys = five(Type::Float);
  Robot robot{1, keys};
  for (const Key& key : keys) {
    robot.roster.tell(key.name, 7.0, 0);
  }
  constexpr std::size_t kSmall = 32;
  int beacons = 0;
  for (int turn = 0; turn < 40; ++turn) {
    const team::Frame frame = robot.speak(0, kSmall);
    beacons += std::get<team::ValueId>(frame.items.at(0).id).topic == team::kBeaconTopic ? 1 : 0;
  }
  EXPECT_EQ(beacons, 10);
}

struct NewsInEveryFrame : testing::Test {
  static constexpr std::uint8_t kFrames = 160;
  std::vector<Key> keys = five(Type::Float);
  Robot robot{1, keys};

  std::vector<team::ValueId> leaders(const std::vector<std::uint8_t>& changing) {
    for (const Key& key : keys) {
      robot.roster.tell(key.name, 7.0, 0);
    }
    robot.roster.set_heard({0}, {{2, {}}, {3, {}}, {4, {}}, {5, {}}}, 0);
    std::vector<team::ValueId> found;
    for (std::uint8_t now = 0; now < kFrames; ++now) {
      for (const std::uint8_t other : {2, 3, 4, 5}) {
        const bool changes = std::ranges::contains(changing, other);
        const team::Beacon beacon{.mission = static_cast<std::uint8_t>(changes ? now % 3 : 0),
                                  .hears = {{1, {}}}};
        robot.roster.hear({.sender = other,
                           .items = {{.id = team::ValueId{.source = other, .sequence = now},
                                      .part = {},
                                      .content = encode(beacon)}}},
                          now);
      }
      constexpr std::size_t kSmall = 32;
      found.push_back(std::get<team::ValueId>(robot.speak(now, kSmall).items.at(0).id));
    }
    return found;
  }
};

TEST_F(NewsInEveryFrame, LeavesHalfOfTheFramesToTheValues) {
  const auto found = leaders({2, 3, 4, 5});
  EXPECT_EQ(std::ranges::count(found, team::kBeaconTopic, &team::ValueId::topic), kFrames / 2);
}

TEST_F(NewsInEveryFrame, DoesNotHoldUpABeaconThatSaysNothingNew) {
  const auto found = leaders({2, 4});
  for (const std::uint8_t quiet : {1, 3, 5}) {
    EXPECT_GE(std::ranges::count_if(found,
                                    [&](const team::ValueId& each) {
                                      return each.topic == team::kBeaconTopic &&
                                             each.source == quiet;
                                    }),
              kFrames / 4 / 6)
        << int{quiet};
  }
}

TEST(Roster, ABeaconNobodyIsKnownToNeedTakesNoRoomFromAValue) {
  Robot robot{1, {level()}};
  robot.roster.tell("example.level", 7.0, 0);
  std::vector<team::Item> led_by_beacons;
  for (const std::uint8_t now : {0, 1, 2, 3, 4}) {
    const team::Item spare{.id = team::ValueId{.source = 2, .sequence = now},
                           .part = {},
                           .content = encode(team::Beacon{})};
    robot.roster.hear({.sender = 2, .items = {spare}}, now);
    constexpr std::size_t kTwoItems = 40;
    led_by_beacons = robot.speak(now, kTwoItems).items;
  }
  ASSERT_EQ(led_by_beacons.size(), 2);
  EXPECT_NE(std::get<team::ValueId>(led_by_beacons.back().id).topic, team::kBeaconTopic);
}

TEST(Roster, WhatIsTooLargeForALinkIsSaidOnceAndTheRestIsSent) {
  Robot scout{1, {level(), shared(telemetry("example.text", Type::String, ""), 5)}};
  scout.roster.tell("example.level", 7.0, 0);
  scout.roster.tell("example.text", std::string(70'000, 'a'), 0);
  EXPECT_EQ(scout.speak(0).items.size(), 4);
  EXPECT_EQ(scout.speak(0).items.size(), 4);
  EXPECT_EQ(scout.log, std::vector<std::string>{"'example.text' takes 70004 bytes, and a link with "
                                                "frames of 1400 carries 65536 at most, so no robot "
                                                "gets it there"});
}

struct OnlySound : testing::Test {
  static constexpr double kTurn = 10;
  static std::vector<Key> keys() {
    std::vector<Key> all = five(Type::Bool);
    all.push_back(level(60));
    return all;
  }
  void turn() {
    now += kTurn;
    scout.roster.tell("example.level", now, now);
    const team::Frame frame = scout.speak(now, team::kLeastFrame);
    EXPECT_LE(encode(frame).size(), team::kLeastFrame);
    if (arrives()) {
      reader.roster.hear(frame, now);
    }
  }
  std::function<bool()> arrives = [] { return true; };
  double now = 0;
  Robot scout{1, keys()};
  Robot reader{2, keys()};
};

TEST_F(OnlySound, AMissionReadsAnotherRobotByItsRole) {
  scout.roster.set_role("scout");
  for (int each = 0; each < 20; ++each) {
    turn();
  }
  ASSERT_EQ(reader.scouts().size(), 1);
  EXPECT_LE(now - reader.last().at(0).written, 6 * kTurn);
  EXPECT_EQ(reader.roster.peers(now).at(0).name, "auv1");
  EXPECT_TRUE(scout.log.empty());
}

TEST_F(OnlySound, ALongNameArrivesAlsoWhenFramesAreLost) {
  const std::string role(64, 'x');
  scout.roster.set_role(role);
  std::mt19937 random{1};  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed)
  arrives = [&random] { return random() % 3 != 0; };
  for (int each = 0; each < 200; ++each) {
    turn();
  }
  EXPECT_EQ(reader.roster.peers(now).at(0).role, role);
}

struct WithText : testing::Test {
  static std::vector<Key> keys() {
    return {level(60), shared(telemetry("example.text", Type::String, ""), 60)};
  }
  WithText() {
    writer.roster.set_role("scout");
    reader.roster.set_reads({"example.text"});
  }
  std::size_t arrivals(int turns) {
    std::set<std::uint64_t> all;
    for (int each = 0; each < turns; ++each) {
      now += turn_s;
      writer.roster.set_heard({0}, {{2, {}}}, now);
      reader.roster.set_heard({0}, {{1, {}}}, now);
      writer.roster.tell("example.level", now, now);
      writer.roster.tell("example.text", text, now);
      reader.roster.hear(writer.speak(now, team::kLeastFrame), now);
      writer.roster.hear(reader.speak(now, team::kLeastFrame), now);
      for (const team::Heard& heard :
           reader.roster.last_of({.role = "scout", .key = "example.text"})) {
        all.insert(heard.arrival);
      }
    }
    return all.size();
  }
  int warnings() {
    return static_cast<int>(std::ranges::count_if(writer.log, [](const std::string& line) {
      return line.starts_with("'example.text' takes ");
    }));
  }
  std::string text = std::string(70, 'a');
  double turn_s = 3;
  double now = 0;
  Robot writer{1, keys()};
  Robot reader{2, keys()};
};

TEST_F(WithText, AKeyThatIsTooSlowDuringTheMeetingArrivesAfterIt) {
  turn_s = 5;
  EXPECT_EQ(arrivals(30), 0);
  EXPECT_GT(arrivals(300), 10);
  EXPECT_EQ(warnings(), 0);
}

TEST_F(WithText, AKeyThatNobodyReadIsAsFastAsAnyOnceItIsRead) {
  reader.roster.set_reads({"example.level"});
  arrivals(300);
  EXPECT_EQ(warnings(), 0);
  reader.roster.set_reads({"example.text"});
  EXPECT_GT(arrivals(300), 10);
}

TEST_F(WithText, AKeyThatIsAlwaysTooSlowIsNamedOnceAndArrivesAgainWhenItIsShorter) {
  text.resize(1000, 'a');
  EXPECT_EQ(arrivals(300), 0);
  EXPECT_EQ(warnings(), 1);
  EXPECT_EQ(writer.log.back(),
            "'example.text' takes 1004 bytes, and three times in a row it was older than its 60 s "
            "before all of it was sent over a link with frames of 32. Make it shorter or give it a "
            "longer max age");
  text.resize(70);
  EXPECT_GT(arrivals(300), 10);
}

TEST_F(OnlySound, ARobotThatStartsAgainGetsTheNameInTurnAnew) {
  const auto meet_reader = [this](std::uint8_t run) {
    Robot started{2, keys(), 0, run};
    started.roster.set_heard({0}, {{1, {}}}, now);
    scout.roster.set_heard({0}, {{2, {}}}, now);
    scout.roster.hear(started.speak(now), now);
    int names = 0;
    for (int each = 0; each < 40; ++each) {
      now += kTurn;
      for (const team::Item& item : scout.speak(now, team::kLeastFrame).items) {
        names += std::get<team::ValueId>(item.id).topic == team::kWhoTopic ? 1 : 0;
      }
    }
    return names;
  };
  EXPECT_GE(meet_reader(0), 10);
  EXPECT_LT(meet_reader(0), 5);
  EXPECT_GE(meet_reader(1), 10);
}

TEST_F(OnlySound, ALastWordInSeveralFramesIsSaidToItsEnd) {
  team::Ears many;
  for (std::uint8_t other = 20; other < 40; ++other) {
    many[other] = {};
  }
  for (int turns_before = 0; turns_before < 20; ++turns_before) {
    Robot quiet{1, keys()};
    Robot hearer{2, keys()};
    now = 0;
    quiet.roster.set_heard({0}, many, now);
    for (int each = 0; each < turns_before; ++each) {
      now += kTurn;
      hearer.roster.hear(quiet.speak(now, team::kLeastFrame), now);
    }
    quiet.roster.set_silence(now + 1000, now);
    int frames = 0;
    while (const auto items = quiet.roster.next_items(now, {0}, team::kLeastFrame)) {
      hearer.roster.hear({.sender = 1, .items = *items}, now);
      now += kTurn;
      ASSERT_LT(++frames, 10);
    }
    EXPECT_GT(frames, 1);
    EXPECT_GT(hearer.roster.silent_until(1), now + 500) << turns_before;
  }
}

TEST(Roster, RobotsWithOneNumberAreSaidOnceAndNotRead) {
  Robot one{1, {level()}};
  Robot other{1, {level()}, 9};
  Robot third{1, {level()}, 10};
  Robot reader{2, {level()}};
  for (Robot* robot : {&one, &other, &third}) {
    robot->roster.set_role("scout");
    robot->roster.tell("example.level", 7.0, 0);
    robot->roster.set_heard({0}, {{2, {}}}, 0);
  }
  reader.roster.set_heard({0}, {{1, {}}}, 0);
  double now = 0;
  for (Robot* robot : {&one, &other, &third}) {
    now += 1.5;
    reader.roster.hear(robot->speak(now), now);
    EXPECT_EQ(reader.scouts().size(), 1);
    EXPECT_TRUE(reader.roster.ways().contains(1));
  }
  const std::size_t before = reader.log.size();
  for (int turn = 0; turn < 3; ++turn) {
    for (Robot* robot : {&one, &third}) {
      now += 1.5;
      reader.roster.hear(robot->speak(now), now);
    }
  }
  EXPECT_EQ(reader.log.size(), before + 2);
  EXPECT_TRUE(reader.log.at(before).contains("two robots have the number 1"));
  EXPECT_EQ(reader.log.back(), "robot 1 is out of reach");
  EXPECT_TRUE(reader.roster.ways().empty());
  EXPECT_TRUE(reader.roster.peers(now).empty());
  EXPECT_TRUE(reader.scouts().empty());
}

TEST_F(ScoutAndReader, ALateBeaconOfTheRobotThatHadTheNumberBeforeIsNoSecondRobot) {
  for (const std::size_t first : {0, 1}) {
    Robot chaser{2, {level()}};
    chaser.roster.hear(scout.speak(0), 0);
    Robot other{1, {level()}, 9};
    other.roster.set_role("scout");
    other.roster.tell("example.level", 8.0, 10);
    team::Frame begin = other.speak(10);
    begin.items = {begin.items.at(first)};
    chaser.roster.hear(begin, 10);
    team::Frame late = Robot{1, {level()}}.speak(5);
    late.sender = 3;
    late.items.at(0).age = team::code_age(6);
    chaser.roster.hear(late, 11);
    chaser.roster.hear(other.speak(12), 12);
    EXPECT_EQ(chaser.scouts(), std::vector<double>{8});
  }
}

TEST_F(ScoutAndReader, WhatCameBeforeTheFirstBeaconStays) {
  team::Frame frame = scout.speak(0);
  std::ranges::rotate(frame.items, frame.items.begin() + 2);
  reader.roster.hear(frame, 0);
  EXPECT_EQ(reader.scouts().size(), 1);
}

TEST_F(ScoutAndReader, ItsOwnBeaconThatComesBackIsNoOtherRobot) {
  team::Frame echo = reader.speak(0);
  echo.sender = 3;
  reader.roster.hear(echo, 5);
  EXPECT_TRUE(reader.log.empty());
}

TEST_F(ScoutAndReader, AFrameThatComesLateBringsNothingOldBack) {
  const team::Frame first = scout.speak(0);
  scout.roster.tell("example.level", 8.0, 0.1);
  const team::Frame second = scout.speak(0.1);
  reader.roster.hear(second, 0.1);
  reader.roster.hear(first, 0);
  EXPECT_EQ(reader.scouts(), std::vector<double>{8});
  scout.roster.set_role("");
  reader.roster.hear(scout.speak(0.2), 0.2);
  reader.roster.hear(second, 0.1);
  EXPECT_TRUE(reader.scouts().empty());
}

TEST_F(ScoutAndReader, AValueHeardAgainKeepsItsYoungestAgeAndIsNoNewOne) {
  reader.roster.hear(scout.speak(3), 3);
  const team::Heard before = reader.last().at(0);
  for (const double sent : {3.2, 3.0}) {
    reader.roster.hear(scout.speak(3), sent);
    EXPECT_NEAR(reader.last().at(0).written, before.written + 0.2, 1e-6);
    EXPECT_EQ(reader.last().at(0).arrival, before.arrival);
  }
  scout.roster.tell("example.level", 7.0, 4);
  reader.roster.hear(scout.speak(4), 4);
  EXPECT_NE(reader.last().at(0).arrival, before.arrival);
}

TEST_F(ScoutAndReader, KeysMatchByNameAlsoAfterAStartWithOtherOnes) {
  const std::vector<Key> both{shared(telemetry("example.first", Type::Bool, ""), 5), level()};
  Robot before{1, both};
  Robot chaser{2, both};
  before.roster.set_role("scout");
  before.roster.tell("example.first", true, 0);
  before.roster.tell("example.first", false, 0);
  scout.roster.tell("example.level", 7.0, 1);
  chaser.roster.hear(before.speak(0), 0);
  chaser.roster.hear(scout.speak(2), 2);
  chaser.roster.hear(before.speak(0), 0);
  EXPECT_EQ(chaser.scouts(), std::vector<double>{7});
}

TEST_F(ScoutAndReader, ARobotThatStartsAgainAtOnceLosesItsOldRole) {
  Robot again{1, {level()}};
  again.roster.set_role("tender");
  reader.roster.hear(scout.speak(0), 0);
  for (int tenth = 1; tenth < 20; ++tenth) {
    reader.roster.hear(again.speak(tenth / 10.0), tenth / 10.0);
  }
  EXPECT_TRUE(reader.scouts().empty());
}

team::Frame only(team::Frame frame, std::uint8_t topic) {
  std::erase_if(frame.items, [topic](const team::Item& item) {
    return std::get<team::ValueId>(item.id).topic != topic;
  });
  return frame;
}

TEST(Roster, AMessageFromBeforeAStartIsOlderThanTheFirstOnesAfterIt) {
  for (const std::uint8_t run : {1, 255}) {
    Robot before{1, {level()}, 0, run};
    Robot again{1, {level()}, 0, static_cast<std::uint8_t>(run + 1)};
    Robot reader{2, {level()}};
    for (Robot* robot : {&before, &again}) {
      robot->roster.set_role("scout");
    }
    for (const double value : {5.0, 6.0, 7.0}) {
      before.roster.tell("example.level", value, 0);
    }
    again.roster.tell("example.level", 8.0, 0.1);
    const team::Frame late = before.speak(0);
    reader.roster.hear(late, 0);
    reader.roster.hear(again.speak(0.1), 0.1);
    EXPECT_EQ(reader.scouts(), std::vector<double>{8});
    reader.roster.hear(late, 0);
    EXPECT_EQ(reader.scouts(), std::vector<double>{8});
    EXPECT_EQ(reader.log, (std::vector<std::string>{"robot 1 is auv1, with the role scout",
                                                    "robot 1 has started again"}));
  }
}

TEST(Roster, AValueSentAfterAStartIsReadByTheTopicsOfThatStartOnly) {
  const Key other = shared(telemetry("example.other", Type::Float, ""), 5);
  Robot before{1, {other, level()}, 0, 1};
  Robot again{1, {level(), other}, 0, 2};
  Robot reader{2, {level()}};
  for (Robot* robot : {&before, &again}) {
    robot->roster.set_role("scout");
    robot->roster.tell("example.other", 1.0, 0);
    robot->roster.tell("example.level", 7.0, 0);
  }
  reader.roster.hear(before.speak(0), 0);
  again.roster.tell("example.other", 2.0, 10);
  again.roster.tell("example.level", 8.0, 10);
  const team::Frame frame = again.speak(10);
  reader.roster.hear(only(frame, team::kFirstShared + 1), 10);
  EXPECT_EQ(reader.scouts(), std::vector<double>{7});
  EXPECT_NEAR(reader.last().at(0).written, 0, 0.1);
  reader.roster.hear(only(frame, team::kTopicsTopic), 10);
  EXPECT_EQ(reader.scouts(), std::vector<double>{7});
  reader.roster.hear(only(frame, team::kFirstShared), 10);
  EXPECT_EQ(reader.scouts(), std::vector<double>{8});
}

TEST(Roster, NoValueStaysWhenTheTopicsOfOneRunGetOtherNumbers) {
  const Key other = shared(telemetry("example.other", Type::Float, ""), 5);
  Robot before{1, {other, level()}, 0, 1};
  Robot again{1, {level(), other}, 0, 1};
  Robot reader{2, {level()}};
  before.roster.set_role("scout");
  again.roster.set_role("scout");
  before.roster.tell("example.level", 7.0, 0);
  again.roster.tell("example.other", 2.0, 10);
  reader.roster.hear(before.speak(0), 0);
  const team::Frame frame = again.speak(10);
  reader.roster.hear(only(frame, team::kFirstShared + 1), 10);
  EXPECT_EQ(reader.scouts(), std::vector<double>{2});
  reader.roster.hear(only(frame, team::kTopicsTopic), 10);
  EXPECT_TRUE(reader.scouts().empty());
}

TEST(Roster, TheLastValueStaysWhenItsRobotStartsAgain) {
  Robot before{1, {level()}, 0, 1};
  Robot again{1, {level()}, 0, 2};
  Robot reader{2, {level()}};
  before.roster.set_role("scout");
  again.roster.set_role("scout");
  before.roster.tell("example.level", 7.0, 0);
  reader.roster.hear(before.speak(0), 0);
  reader.roster.hear(again.speak(10), 10);
  EXPECT_EQ(reader.scouts(), std::vector<double>{7});
  EXPECT_NEAR(reader.last().at(0).written, 0, 0.1);
}

TEST(Roster, EveryFrameFitsItsLinkAndIsReadBackAsItWas) {
  const std::vector<Key> keys = five(Type::String);
  Robot robot{1, keys};
  for (std::size_t length = 200; length < 280; length += 20) {
    for (std::size_t own = 0; own < keys.size(); ++own) {
      robot.roster.tell(keys[own].name, std::string(length + (own * 7), 'x'), 0);
    }
    for (std::size_t room = 64; room < 700; ++room) {
      const team::Frame frame = robot.speak(0, room);
      const team::Bytes bytes = encode(frame);
      EXPECT_TRUE(!frame.items.empty() && bytes.size() <= room);
      EXPECT_EQ(team::decode(bytes), frame);
    }
  }
}

TEST_F(ScoutAndReader, ADamagedListOfTopicsChangesNothing) {
  reader.roster.hear(scout.speak(0), 0);
  scout.roster.tell("example.level", 8.0, 0);
  team::Frame frame = scout.speak(0);
  for (team::Item& item : frame.items) {
    if (std::get<team::ValueId>(item.id).topic == team::kTopicsTopic) {
      item.content.pop_back();
    }
  }
  reader.roster.hear(frame, 0);
  EXPECT_EQ(reader.scouts(), std::vector<double>{8});
}

TEST_F(ScoutAndReader, APartAndAnItemOfAnotherSourceThanItsFrameAreNotTaken) {
  team::Frame frame = scout.speak(0);
  frame.sender = 3;
  reader.roster.hear(frame, 0);
  EXPECT_TRUE(reader.log.empty());
  frame.sender = 1;
  frame.items.back().part = team::Part{.number = 0, .of = 2};
  reader.roster.hear(frame, 0);
  EXPECT_TRUE(reader.scouts().empty());
}

TEST_F(ScoutAndReader, APeerIsListedWithWhatItSaidAndStaysWhenItFallsSilent) {
  scout.roster.set_mission(team::MissionState::Running, 0);
  EXPECT_TRUE(reader.roster.peers(0).empty());
  reader.roster.set_heard({0}, {{1, {}}}, 100);
  reader.roster.hear(scout.speak(0), 100);
  team::Peer peer{.number = 1,
                  .id = Id{.bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}},
                  .name = "auv1",
                  .role = "scout",
                  .silent_s = 3,
                  .direct = true,
                  .path = {},
                  .mission = team::MissionState::Running,
                  .holder = {},
                  .speaks_in_s = {}};
  EXPECT_EQ(reader.roster.peers(103), std::vector{peer});
  reader.roster.set_heard({0}, {}, 160);
  peer.direct = false;
  peer.silent_s = 60;
  EXPECT_EQ(reader.roster.peers(160), std::vector{peer});
}

TEST_F(ScoutAndReader, APeerSaysWhatItFliesAsSoonAsThatChanges) {
  using enum team::MissionState;
  double now = 0;
  for (const auto state : {Idle, Running, Recovering, Idle}) {
    now += 0.1;
    scout.roster.set_mission(state, now);
    reader.roster.hear(scout.speak(now), now);
    EXPECT_EQ(reader.roster.peers(now).at(0).mission, state);
  }
}

const team::Operators kTwo{{1, {.name = "station-1", .role = 1}}, {2, {.name = "lead", .role = 2}}};
const team::Operators kSwapped{{1, {.name = "lead", .role = 2}},
                               {2, {.name = "station-1", .role = 1}}};

std::optional<team::Holder> seen(const Robot& reader) {
  return reader.roster.peers(0).at(0).holder;
}
std::ptrdiff_t warnings(const Robot& robot) {
  return std::ranges::count_if(robot.log, [](const std::string& line) {
    return line.contains("has another list of operators in its authority file");
  });
}

TEST(Roster, APeerSaysWhoHoldsControlOfItAsSoonAsThatChanges) {
  Robot held{1, {}, 0, 0, kTwo};
  Robot reader{2, {}, 0, 0, kTwo};
  double now = 0;
  const auto after = [&](std::uint8_t number) {
    now += 0.1;
    held.roster.set_holder(number, now);
    reader.roster.hear(held.speak(now), now);
    return seen(reader);
  };
  EXPECT_EQ(after(0), std::nullopt);
  EXPECT_EQ(after(1), (team::Holder{.number = 1, .name = "station-1"}));
  EXPECT_EQ(after(2), (team::Holder{.number = 2, .name = "lead"}));
  EXPECT_EQ(after(3), (team::Holder{.number = 3, .name = ""}));
  EXPECT_EQ(after(0), std::nullopt);
  EXPECT_EQ(warnings(held) + warnings(reader), 0);
}

TEST(Roster, AHolderHasNoNameWhereTheAuthorityFilesDifferAndBothRobotsSaySo) {
  Robot held{1, {}, 0, 0, kTwo};
  Robot reader{2, {}, 0, 0, kSwapped};
  held.roster.set_holder(1, 0);
  for (const std::string role : {"scout", "tender"}) {
    held.roster.set_role(role);
    reader.roster.hear(held.speak(0), 0);
    held.roster.hear(reader.speak(0), 0);
    EXPECT_EQ(seen(reader), (team::Holder{.number = 1, .name = ""}));
  }
  EXPECT_EQ(warnings(held), 1);
  EXPECT_EQ(warnings(reader), 1);
}

TEST(Roster, ARobotWithoutAnAuthorityFileDiffersFromNobody) {
  Robot held{1, {}, 0, 0, kTwo};
  Robot reader{2, {}};
  held.roster.set_holder(1, 0);
  reader.roster.hear(held.speak(0), 0);
  held.roster.hear(reader.speak(0), 0);
  EXPECT_EQ(seen(reader), (team::Holder{.number = 1, .name = ""}));
  EXPECT_EQ(seen(held), std::nullopt);
  EXPECT_EQ(warnings(held) + warnings(reader), 0);
}

TEST(Roster, AMissionStateThatIsNotKnownReadsAsNothing) {
  for (const std::uint8_t code : {0, 4, 63}) {
    Robot reader{2, {}};
    reader.roster.hear({.sender = 1,
                        .items = {{.id = team::ValueId{.source = 1},
                                   .part = {},
                                   .content = encode(team::Beacon{.mission = code, .hears = {}})}}},
                       0);
    ASSERT_EQ(reader.roster.peers(0).size(), 1);
    EXPECT_EQ(reader.roster.peers(0)[0].mission, std::nullopt);
  }
}

TEST_F(ScoutAndReader, AnyFrameEndsTheSilenceAndALateOneDoesNotBringItBack) {
  reader.roster.hear(scout.speak(0), 0);
  reader.roster.hear({.sender = 1, .items = {}}, 9);
  reader.roster.hear({.sender = 1, .items = {}}, 8);
  EXPECT_EQ(reader.roster.peers(10).at(0).silent_s, 1);
}

TEST_F(ScoutAndReader, ABeaconPassedOnEndsTheSilenceAtTheTimeItWasWritten) {
  reader.roster.hear(scout.speak(0), 0);
  const auto pass_on = [this](double written, double sent) {
    team::Frame frame = scout.speak(written);
    frame.sender = 3;
    std::erase_if(frame.items, [](const team::Item& item) {
      return std::get<team::ValueId>(item.id).topic != team::kBeaconTopic;
    });
    frame.items.at(0).age = team::code_age(sent - written);
    reader.roster.hear(frame, sent);
    return reader.roster.peers(sent).at(0).silent_s;
  };
  EXPECT_NEAR(pass_on(10, 14), 4, 0.2);
  reader.roster.hear({.sender = 1, .items = {}}, 20);
  EXPECT_EQ(pass_on(18, 21), 1);
}

TEST_F(ScoutAndReader, TheLastWordComesFirstOnceOnEachLinkAndThenNothing) {
  const auto word = [this](double now, team::OwnLink link) {
    const auto items = scout.roster.next_items(now, link, team::kLeastFrame);
    return items ? team::decode_beacon(items->at(0).content).value().silence : std::nullopt;
  };
  scout.roster.next_items(0, {0}, team::kLeastFrame);
  scout.log.clear();
  scout.roster.set_silence(100, 0);
  EXPECT_EQ(word(0, {0}), team::code_silence(100));
  EXPECT_EQ(word(50, {1}), team::code_silence(50));
  EXPECT_FALSE(scout.roster.next_items(51, {0}, kRoom));
  EXPECT_FALSE(scout.roster.next_items(51, {1}, kRoom));
  scout.roster.set_silence(100, 52);
  EXPECT_FALSE(scout.roster.next_items(52, {0}, kRoom));
  scout.roster.set_silence(200, 60);
  EXPECT_EQ(word(60, {0}), team::code_silence(140));
  EXPECT_FALSE(scout.roster.next_items(61, {0}, kRoom));
  EXPECT_TRUE(scout.roster.next_items(200, {0}, kRoom));
  scout.roster.set_silence(std::nullopt, 201);
  scout.roster.set_silence(200, 100);
  EXPECT_EQ(word(100, {0}), team::code_silence(100));
  EXPECT_EQ(scout.log, (std::vector<std::string>{
                           "goes silent for 100 s at most, and only listens", "speaks again",
                           "goes silent for 100 s at most, and only listens"}));
}

TEST_F(ScoutAndReader, OnlyARobotThatHasSaidWhoItIsIsAPeer) {
  reader.roster.hear({.sender = 1, .items = {}}, 0);
  EXPECT_TRUE(reader.roster.peers(0).empty());
}

struct TwoThatHearEachOther : testing::Test {
  TwoThatHearEachOther() { tell(0); }
  void tell(double now) {
    for (const std::string key : {"a", "b", "c", "d", "e"}) {
      scout.roster.tell(key, 7.0, now);
    }
  }
  void turn(double now) {
    scout.roster.set_heard({0}, {{2, {}}}, now);
    reader.roster.set_heard({0}, {{1, {}}}, now);
    reader.roster.hear(scout.speak(now), now);
    scout.roster.hear(reader.speak(now), now);
  }
  std::vector<std::uint8_t> sent(double now, std::size_t room = kRoom) {
    return scout.values_sent(now, room);
  }
  using Topics = std::vector<std::uint8_t>;
  const Topics kNoneFirst{4, 5, 6, 7, 8};
  const Topics kSecondFirst{5, 4, 6, 7, 8};
  std::vector<Key> keys = five(Type::Float);
  Robot scout{1, keys};
  Robot reader{2, keys};
};

TEST_F(TwoThatHearEachOther, WhatTheOtherReadsIsSentFirstAlsoAfterItReadsSomethingElse) {
  reader.roster.set_reads({"b", "d"});
  turn(0);
  turn(1);
  EXPECT_EQ(sent(1), (Topics{5, 7, 4, 6, 8}));
  reader.roster.set_reads({"c"});
  turn(2);
  EXPECT_EQ(sent(2), (Topics{6, 4, 5, 7, 8}));
  reader.roster.set_reads({});
  turn(3);
  EXPECT_EQ(sent(3), kNoneFirst);
}

TEST_F(TwoThatHearEachOther, WhatNobodyReadsTakesLittleRoomFromWhatIsReadAndIsStillSent) {
  constexpr std::size_t kRoomForOneValue = 50;
  reader.roster.set_reads({"b"});
  turn(0);
  turn(1);
  std::map<std::uint8_t, int> times;
  constexpr int kFrames = 128;
  for (int frame = 0; frame < kFrames; ++frame) {
    for (const std::uint8_t topic : sent(1, kRoomForOneValue)) {
      ++times[topic];
    }
  }
  for (const std::uint8_t unread : {4, 6, 7, 8}) {
    EXPECT_GT(times[unread], 0) << int{unread};
    EXPECT_LT(times[unread] * 4, times[5]) << int{unread};
  }
}

TEST_F(TwoThatHearEachOther, AReaderOutOfReachHasNothingSentFirstUntilItIsBack) {
  reader.roster.set_reads({"b"});
  turn(0);
  turn(1);
  scout.roster.set_heard({0}, {}, 60);
  EXPECT_EQ(sent(60), kNoneFirst);
  scout.roster.set_heard({0}, {{2, {}}}, 70);
  EXPECT_EQ(sent(70), kSecondFirst);
}

TEST_F(TwoThatHearEachOther, AReaderThatGoesSilentIsSentWhatItReadUntilItsTimeIsOver) {
  reader.roster.set_reads({"b"});
  turn(0);
  turn(1);
  reader.roster.set_silence(300, 2);
  turn(2);
  scout.roster.set_heard({0}, {}, 60);
  EXPECT_EQ(sent(60), kSecondFirst);
  tell(320);
  scout.roster.set_heard({0}, {}, 320);
  EXPECT_EQ(sent(320), kNoneFirst);
}

TEST_F(TwoThatHearEachOther, TheLastWordOfASilentRobotSaysWhatItsNewTreeReads) {
  turn(0);
  turn(1);
  reader.roster.set_reads({"b"});
  reader.roster.set_silence(300, 2);
  constexpr std::size_t kNoRoomForTheName = 90;
  scout.roster.hear(reader.speak(2, kNoRoomForTheName), 2);
  EXPECT_EQ(sent(3), kSecondFirst);
}

TEST_F(TwoThatHearEachOther, OneThatHasNotSaidWhatItReadsMayReadEverything) {
  constexpr std::size_t kNoRoomForItsTopics = 50;
  reader.roster.set_reads({"b"});
  turn(0);
  turn(1);
  Robot third{3, keys};
  third.roster.set_heard({0}, {{1, {}}}, 1);
  scout.roster.set_heard({0}, {{2, {}}, {3, {}}}, 1);
  EXPECT_EQ(sent(1), kSecondFirst);
  scout.roster.hear(third.speak(1, kNoRoomForItsTopics), 1);
  EXPECT_EQ(sent(1), kNoneFirst);
}

TEST_F(TwoThatHearEachOther, WhatAReaderReadBeforeItStartedAgainNoLongerCounts) {
  constexpr std::size_t kNoRoomForItsTopics = 50;
  reader.roster.set_reads({"b"});
  turn(0);
  turn(1);
  EXPECT_EQ(sent(1), kSecondFirst);
  Robot again{2, keys, 0, 1};
  again.roster.set_heard({0}, {{1, {}}}, 2);
  scout.roster.hear(again.speak(2, kNoRoomForItsTopics), 2);
  EXPECT_EQ(sent(2), kNoneFirst);
}

TEST_F(TwoThatHearEachOther, ARobotThatHearsNobodyStillSendsItsValues) {
  EXPECT_EQ(sent(0), kNoneFirst);
}

TEST(Roster, AKeyThatIsReadAsAnotherTypeIsNotSentFirst) {
  const Key first = shared(telemetry("example.first", Type::Float, ""), 5);
  Robot scout{1, {first, shared(telemetry("example.level", Type::Int, ""), 5)}};
  Robot reader{2, {first, level()}};
  scout.roster.tell("example.first", 1.0, 0);
  scout.roster.tell("example.level", std::int64_t{7}, 0);
  reader.roster.set_reads({"example.level"});
  scout.roster.set_heard({0}, {{2, {}}}, 0);
  reader.roster.set_heard({0}, {{1, {}}}, 0);
  scout.roster.hear(reader.speak(0), 0);
  EXPECT_EQ(scout.values_sent(0), (std::vector<std::uint8_t>{4, 5}));
}
}  // namespace
