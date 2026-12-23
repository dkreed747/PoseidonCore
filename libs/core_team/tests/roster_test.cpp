#include "poseidon/core/team/roster.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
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
  return shared(telemetry("example.level", Type::Float, "", max_age_s));
}

struct Robot {
  Robot(std::uint8_t number, const std::vector<Key>& keys, std::uint8_t ident = 0)
      : number{number},
        roster{sharing(keys),
               {.number = number,
                .id = Id{.bytes = {number, ident}},
                .name = "auv" + std::to_string(number)},
               [this](const std::string& line) { log.push_back(line); }} {}
  team::Frame speak(double now, std::size_t room = kRoom) {
    return {.sender = number, .count = 0, .items = roster.next_items(now, turn, room)};
  }
  std::vector<double> scouts(double now) {
    std::vector<double> values;
    for (const team::Heard& heard :
         roster.last_of({.role = "scout", .key = "example.level"}, now)) {
      values.push_back(heard.value->as<double>());
    }
    return values;
  }
  std::uint8_t number;
  std::vector<std::string> log;
  team::Turn turn;
  team::Roster roster;
};

TEST(Roster, AValueIsReadByTheRoleOfItsRobotWithItsAge) {
  Robot scout{1, {telemetry("example.own", Type::Float, ""), level()}};
  Robot chaser{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.own", 1.0, 0);
  scout.roster.tell("example.level", 7.0, 10);
  chaser.roster.hear(scout.speak(12), 100);
  const auto all = chaser.roster.last_of({.role = "scout", .key = "example.level"}, 101);
  ASSERT_EQ(all.size(), 1);
  EXPECT_EQ(all[0].value->as<double>(), 7);
  EXPECT_EQ(all[0].source, (Id{.bytes = {1}}));
  EXPECT_NEAR(all[0].age, 3, 0.1);
  EXPECT_TRUE(chaser.roster.last_of({.role = "tender", .key = "example.level"}, 101).empty());
  EXPECT_TRUE(chaser.roster.last_of({.role = "scout", .key = "example.own"}, 101).empty());
  EXPECT_EQ(chaser.log.front(), "robot 1 is auv1, with the role scout");
}

TEST(Roster, ARoleThatNoRobotHasIsLoggedWithTheRolesThatWereHeard) {
  Robot one{1, {level()}};
  Robot two{2, {level()}};
  Robot reader{3, {level()}};
  const auto look = [&reader] {
    return reader.roster.last_of({.role = "skout", .key = "example.level"}, 0).size();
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
  EXPECT_TRUE(reader.scouts(0).empty() && reader.scouts(1).empty());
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
  EXPECT_EQ(reader.scouts(0), (std::vector<double>{1, 2}));
  two.roster.set_role("");
  reader.roster.hear(two.speak(0), 0);
  EXPECT_EQ(reader.scouts(0), std::vector<double>{1});
}

TEST(Roster, TheSameValueAgainIsNoNewOne) {
  Robot scout{1, {level()}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  const auto arrival = [&](double now) {
    reader.roster.hear(scout.speak(now), now);
    return reader.roster.last_of({.role = "scout", .key = "example.level"}, now).at(0).arrival;
  };
  scout.roster.tell("example.level", 7.0, 0);
  const std::uint64_t first = arrival(0);
  EXPECT_EQ(arrival(3), first);
  EXPECT_NEAR(reader.roster.last_of({.role = "scout", .key = "example.level"}, 3).at(0).age, 3,
              0.1);
  scout.roster.tell("example.level", 7.0, 4);
  EXPECT_NE(arrival(4), first);
}

TEST(Roster, AValuePastItsMaxAgeIsNotSentAndTheLastOneStaysWithItsAge) {
  Robot scout{1, {level(5)}};
  Robot reader{2, {level(5)}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.level", 7.0, 0);
  EXPECT_EQ(scout.speak(5).items.size(), 3);
  EXPECT_EQ(scout.speak(5.1).items.size(), 2);
  reader.roster.hear(scout.speak(0), 0);
  EXPECT_NEAR(reader.roster.last_of({.role = "scout", .key = "example.level"}, 60).at(0).age, 60,
              0.1);
}

TEST(Roster, RobotsThatNumberTheirKeysDifferentlyStillMatchThem) {
  Robot scout{1, {shared(telemetry("example.first", Type::Bool, "")), level()}};
  Robot reader{2, {level(), shared(telemetry("example.last", Type::Bool, ""))}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.first", true, 0);
  scout.roster.tell("example.level", 7.0, 0);
  reader.roster.hear(scout.speak(0), 0);
  EXPECT_EQ(reader.scouts(0), std::vector<double>{7});
}

TEST(Roster, AKeyOfAnotherTypeIsSaidOnceAndNotRead) {
  Robot scout{1, {shared(telemetry("example.level", Type::Int, ""))}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.level", std::int64_t{7}, 0);
  reader.roster.hear(scout.speak(0), 0);
  reader.roster.hear(scout.speak(0), 0);
  EXPECT_TRUE(reader.scouts(0).empty());
  EXPECT_EQ(
      std::ranges::count(
          reader.log, "robot 1 has another type for 'example.level', so its values are not read"),
      1);
}

TEST(Roster, AnotherRobotUnderTheSameNumberStartsWithNothing) {
  Robot scout{1, {level()}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.level", 7.0, 0);
  reader.roster.hear(scout.speak(0), 0);
  team::Roster other{sharing({level()}),
                     {.number = 1, .id = Id{.bytes = {9}}, .name = "new"},
                     [](const std::string&) {}};
  other.set_role("scout");
  team::Turn turn;
  reader.roster.hear({.sender = 1, .count = 0, .items = other.next_items(0, turn, kRoom)}, 0);
  EXPECT_TRUE(reader.scouts(0).empty());
}

TEST(Roster, WhatDoesNotFitOneFrameTakesTurnsAndEachFrameHasRoom) {
  std::vector<Key> keys;
  keys.reserve(5);
  for (int key = 0; key < 5; ++key) {
    keys.push_back(shared(telemetry("example.k" + std::to_string(key), Type::Float, "", 5)));
  }
  Robot scout{1, keys};
  Robot reader{2, keys};
  scout.roster.set_role("scout");
  for (const Key& key : keys) {
    scout.roster.tell(key.name, 7.0, 0);
  }
  constexpr std::size_t kSmall = 60;
  for (int turn = 0; turn < 6; ++turn) {
    const team::Frame frame = scout.speak(0, kSmall);
    EXPECT_LE(team::encode(frame).size(), kSmall);
    reader.roster.hear(frame, 0);
  }
  for (const Key& key : keys) {
    EXPECT_EQ(reader.roster.last_of({.role = "scout", .key = key.name}, 0).size(), 1) << key.name;
  }
}

TEST(Roster, WhatNoFrameHasRoomForIsSaidOnceAndTheRestIsSent) {
  Robot scout{1, {level(), shared(telemetry("example.text", Type::String, ""))}};
  scout.roster.tell("example.level", 7.0, 0);
  scout.roster.tell("example.text", std::string(2000, 'a'), 0);
  EXPECT_EQ(scout.speak(0).items.size(), 3);
  EXPECT_EQ(scout.speak(0).items.size(), 3);
  EXPECT_EQ(scout.log, std::vector<std::string>{"'example.text' does not fit in a frame of 1400 "
                                                "bytes, so no robot gets it there"});
}

TEST(Roster, TwoRobotsWithOneNumberAreSaidOnceAndNotRead) {
  Robot one{1, {level()}};
  Robot other{1, {level()}, 9};
  Robot reader{2, {level()}};
  for (Robot* robot : {&one, &other}) {
    robot->roster.set_role("scout");
    robot->roster.tell("example.level", 7.0, 0);
  }
  reader.roster.hear(one.speak(0), 0);
  reader.roster.hear(other.speak(0), 0);
  EXPECT_EQ(reader.scouts(0).size(), 1);
  const std::size_t before = reader.log.size();
  for (int turn = 0; turn < 3; ++turn) {
    reader.roster.hear(one.speak(0), 0);
    reader.roster.hear(other.speak(0), 0);
  }
  EXPECT_EQ(reader.log.size(), before + 1);
  EXPECT_TRUE(reader.log.back().contains("both have the number 1"));
  EXPECT_TRUE(reader.scouts(0).empty());
}

TEST(Roster, ADamagedListOfTopicsChangesNothing) {
  Robot scout{1, {level()}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.level", 7.0, 0);
  reader.roster.hear(scout.speak(0), 0);
  scout.roster.tell("example.level", 8.0, 0);
  team::Frame frame = scout.speak(0);
  for (team::Item& item : frame.items) {
    if (std::get<team::ValueId>(item.id).topic == team::kTopicsTopic) {
      item.content.pop_back();
    }
  }
  reader.roster.hear(frame, 0);
  EXPECT_EQ(reader.scouts(0), std::vector<double>{8});
}

TEST(Roster, AnItemOfAnotherSourceThanItsFrameIsNotTaken) {
  Robot scout{1, {level()}};
  Robot reader{2, {level()}};
  scout.roster.set_role("scout");
  scout.roster.tell("example.level", 7.0, 0);
  team::Frame frame = scout.speak(0);
  frame.sender = 3;
  reader.roster.hear(frame, 0);
  EXPECT_TRUE(reader.log.empty());
  EXPECT_TRUE(reader.scouts(0).empty());
}
}  // namespace
