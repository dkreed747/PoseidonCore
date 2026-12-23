#include "poseidon/core/team/graph.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/team/neighbour.hpp"
#include "poseidon/core/team/roster.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace poseidon::team;
using poseidon::Capacity;

constexpr Capacity kRadio{.frame = 200, .turn_s = 0.5, .air_s = 0.01};
constexpr Capacity kSound{.frame = 32, .turn_s = 9.6, .air_s = 3.2};
constexpr double kRadioCost = 0.2;
constexpr double kSoundCost = 6.8;

struct Hop {
  int from;
  int to;
};

struct World {
  struct Robot {
    explicit Robot(std::uint8_t number, std::uint8_t ident)
        : roster{poseidon::Registry{},
                 {.number = number,
                  .id = {.bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, number, ident}},
                  .name = "r" + std::to_string(number),
                  .operators = {{7, {.name = "lead", .role = 2}}}},
                 [this](const std::string& line) { log.push_back(line); }} {}
    std::vector<std::string> log;
    Roster roster;
    std::map<std::string, std::map<std::uint8_t, Neighbour>> near;
    std::map<std::string, std::uint8_t> counts;
  };
  struct Medium {
    std::string name;
    Capacity can;
    std::vector<std::uint8_t> robots;
    std::vector<double> next;
  };

  void join(const std::string& name, const Capacity& can,
            const std::vector<std::uint8_t>& numbers) {
    Medium medium{.name = name, .can = can, .robots = numbers, .next = {}};
    for (const std::uint8_t number : numbers) {
      robots.try_emplace(number, number, 0);
      medium.next.push_back(can.turn_s * static_cast<double>(medium.next.size()) /
                            static_cast<double>(numbers.size()));
    }
    media.push_back(medium);
  }
  Frame speak(std::uint8_t number, const Medium& medium) {
    Robot& robot = robots.at(number);
    Frame frame{.sender = number,
                .count = ++robot.counts[medium.name],
                .items = robot.roster.next_items(now, medium.name, medium.can.frame)};
    EXPECT_LE(encode(frame).size(), medium.can.frame);
    return frame;
  }
  void tell_heard() {
    for (const Medium& medium : media) {
      for (const std::uint8_t number : medium.robots) {
        if (!robots.contains(number)) {
          continue;
        }
        Steps steps;
        for (const auto& [other, neighbour] : robots.at(number).near[medium.name]) {
          if (!neighbour.is_lost(now, medium.can)) {
            steps[other] = neighbour.step();
          }
        }
        robots.at(number).roster.set_heard(medium.name, steps, now);
      }
    }
  }
  void run(double seconds) {
    constexpr double kTick = 0.1;
    for (const double end = now + seconds; now < end;
         now += kTick) {  // NOLINT(*-float-loop-counter)
      tell_heard();
      for (Medium& medium : media) {
        for (std::size_t at = 0; at < medium.robots.size(); ++at) {
          if (now < medium.next[at] || !robots.contains(medium.robots[at])) {
            continue;
          }
          medium.next[at] += medium.can.turn_s;
          const Frame frame = speak(medium.robots[at], medium);
          if (medium.name == watched) {
            sent.push_back(frame);
          }
          for (const std::uint8_t other : medium.robots) {
            if (other != frame.sender && robots.contains(other) &&
                arrives({.from = frame.sender, .to = other}, medium.name)) {
              Robot& hearer = robots.at(other);
              hearer.near[medium.name][frame.sender].hear(now, medium.can, frame.count);
              hearer.roster.hear(frame, now - medium.can.air_s);
            }
          }
        }
      }
    }
  }
  int next(Hop way) {
    const Ways& ways = robots.at(static_cast<std::uint8_t>(way.from)).roster.ways();
    const auto found = ways.find(static_cast<std::uint8_t>(way.to));
    return found == ways.end() ? 0 : found->second.next;
  }
  double latency(Hop way) {
    return robots.at(static_cast<std::uint8_t>(way.from))
        .roster.ways()
        .at(static_cast<std::uint8_t>(way.to))
        .latency_s;
  }

  std::map<std::uint8_t, int> passed_on() {
    std::map<std::uint8_t, int> times;
    for (const Frame& frame : sent) {
      for (const Item& item : frame.items) {
        times[frame.sender] += std::get<ValueId>(item.id).source != frame.sender ? 1 : 0;
      }
    }
    return times;
  }

  std::map<std::uint8_t, Robot> robots;
  std::vector<Medium> media;
  std::function<bool(Hop, const std::string&)> arrives = [](Hop, const std::string&) {
    return true;
  };
  std::string watched;
  std::vector<Frame> sent;
  double now = 0;
};

TEST(Graph, ARobotIsReachedThroughThoseThatHearIt) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.join("sound", kSound, {3, 4});
  world.arrives = [](Hop hop, const std::string&) { return hop.from + hop.to != 4; };
  world.run(120);
  EXPECT_EQ(world.next({1, 2}), 2);
  EXPECT_EQ(world.next({1, 3}), 2);
  EXPECT_EQ(world.next({1, 4}), 2);
  EXPECT_EQ(world.next({2, 4}), 3);
  EXPECT_EQ(world.next({4, 1}), 3);
  EXPECT_NEAR(world.latency({1, 4}), (2 * kRadioCost) + kSoundCost, 0.01);
  EXPECT_NEAR(world.latency({4, 1}), world.latency({1, 4}), 1e-9);
}

TEST(Graph, ARobotThatOnlyOthersHearIsAPeerWithItsPathAndNotItsName) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {2, 3});
  world.robots.at(3).roster.set_mission(MissionState::Recovering, 0);
  world.robots.at(3).roster.set_holder(7, 0);
  world.run(120);
  std::vector<Peer> peers = world.robots.at(1).roster.peers(world.now);
  ASSERT_EQ(peers.size(), 2);
  EXPECT_EQ(peers[0].name, "r2");
  EXPECT_TRUE(peers[0].direct);
  EXPECT_NEAR(peers[0].path.value_or(Path{}).latency_s, kRadioCost, 0.01);
  const Peer& far = peers[1];
  EXPECT_EQ(far.number, 3);
  EXPECT_EQ(far.id, std::nullopt);
  EXPECT_EQ(far.name + far.role, "");
  EXPECT_FALSE(far.direct);
  EXPECT_NEAR(far.path.value_or(Path{}).latency_s, kRadioCost + kSoundCost, 0.01);
  EXPECT_EQ(far.mission, MissionState::Recovering);
  EXPECT_EQ(far.holder, (Holder{.number = 7, .name = "lead"}));
  EXPECT_GT(far.silent_s, kSound.air_s - 0.1);
  EXPECT_LT(far.silent_s, kSound.air_s + (2 * kSound.turn_s));
  world.robots.erase(3);
  world.run(60);
  peers = world.robots.at(1).roster.peers(world.now);
  ASSERT_EQ(peers.size(), 2);
  EXPECT_EQ(peers[1].path, std::nullopt);
  EXPECT_GT(peers[1].silent_s, 60);
}

TEST(Graph, ALinkThatWorksOneWayIsNoWayAndTheMapStaysStill) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.arrives = [](Hop hop, const std::string&) { return hop.from != 1 || hop.to != 3; };
  world.run(10);
  const auto before = world.robots.at(2).log;
  world.run(300);
  EXPECT_EQ(world.next({1, 3}), 2);
  EXPECT_EQ(world.next({3, 1}), 2);
  EXPECT_EQ(world.robots.at(2).log, before);
  EXPECT_EQ(std::ranges::count(world.robots.at(1).log, "robot 3 is reached through robot 2"), 1);
}

TEST(Graph, TwoLinksThatEachWorkOneWayCostAsMuchAsTheWorse) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {1, 2});
  world.arrives = [](Hop hop, const std::string& medium) {
    return medium == "sound" || hop.from == 1;
  };
  world.run(120);
  EXPECT_NEAR(world.latency({1, 2}), kSoundCost, 0.01);
  EXPECT_NEAR(world.latency({2, 1}), kSoundCost, 0.01);
}

TEST(Graph, OfTwoLinksTheBetterOneCounts) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {1, 2});
  world.run(60);
  EXPECT_NEAR(world.latency({1, 2}), kRadioCost, 0.01);
}

TEST(Graph, UnequalLossAtTheTwoEndsGivesBothTheSameWay) {
  World world;
  world.join("rf", kRadio, {1, 2});
  int frame = 0;
  world.arrives = [&frame](Hop hop, const std::string&) {
    return hop.from == 1 || ++frame % 5 == 0;
  };
  world.run(120);
  EXPECT_GT(world.latency({1, 2}), 3 * kRadioCost);
  EXPECT_NEAR(world.latency({1, 2}), world.latency({2, 1}), 1e-9);
}

TEST(Graph, WhenTheBestWayBreaksTheNextBestTakesOver) {
  World world;
  world.join("rf", kRadio, {1, 2, 4});
  world.join("sound", kSound, {1, 3, 4});
  bool is_up = true;
  world.arrives = [&is_up](Hop hop, const std::string& medium) {
    const bool is_direct = hop.from + hop.to == 5 && hop.from != 2 && hop.from != 3;
    return !is_direct && (is_up || medium == "sound");
  };
  world.run(120);
  EXPECT_EQ(world.next({1, 4}), 2);
  is_up = false;
  world.run(60);
  EXPECT_EQ(world.next({1, 4}), 3);
  EXPECT_EQ(world.next({1, 2}), 0);
  is_up = true;
  world.run(60);
  EXPECT_EQ(world.next({1, 4}), 2);
  EXPECT_EQ(world.robots.at(1).log.back(), "robot 4 is reached through robot 2");
}

TEST(Graph, ARobotThatFallsSilentIsOutOfReachForAll) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("far", kRadio, {2, 3});
  world.run(10);
  EXPECT_EQ(world.next({1, 3}), 2);
  world.robots.erase(3);
  world.run(10);
  EXPECT_EQ(world.next({1, 3}), 0);
  EXPECT_EQ(world.robots.at(1).log.back(), "robot 3 is out of reach");
}

TEST(Graph, OnlyTheRobotThatHearsAnotherPassesItsBeaconOnAndEachOnce) {
  World world;
  world.join("rf", kRadio, {1, 2, 3, 4, 5, 6});
  world.join("sound", kSound, {6, 7});
  world.run(60);
  world.watched = "rf";
  world.run(96);
  const auto times = world.passed_on();
  EXPECT_EQ(times.at(1) + times.at(2) + times.at(3) + times.at(4) + times.at(5), 0);
  EXPECT_NEAR(times.at(6), 10, 1);
}

TEST(Graph, SixteenRobotsOnOneSlowLinkAllReachEachOther) {
  World world;
  std::vector<std::uint8_t> all(16);
  std::ranges::generate(all, [number = std::uint8_t{0}]() mutable { return ++number; });
  constexpr Capacity kCrowded{.frame = 32, .turn_s = 51, .air_s = 0.7};
  world.join("sound", kCrowded, all);
  world.run(kCrowded.turn_s * 5);
  for (const auto& [number, robot] : world.robots) {
    EXPECT_EQ(robot.roster.ways().size(), 15) << int{number};
  }
}

TEST(Graph, BeaconsPassAlongALineOnTheSlowestLinks) {
  World world;
  world.join("sound", kSound, {1, 2, 3, 4, 5, 6});
  world.arrives = [](Hop hop, const std::string&) { return std::abs(hop.from - hop.to) == 1; };
  world.run(kSound.turn_s * 40);
  EXPECT_EQ(world.next({1, 6}), 2);
  EXPECT_EQ(world.next({6, 1}), 5);
  EXPECT_NEAR(world.latency({1, 6}), 5 * kSoundCost, 0.1);
}

TEST(Graph, ARobotThatHasSentNoBeaconIsNotReachedYet) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  graph.set_heard("rf", {{2, 0}}, 0);
  EXPECT_TRUE(graph.ways().empty());
  const Item item{.id = ValueId{.source = 2}, .part = {}, .content = {}};
  graph.take(2, item, {.hears = {{1, 0}}}, 0);
  EXPECT_EQ(graph.ways().at(2).next, 2);
}

TEST(Graph, ABeaconThatHasCrossedAllItsLinksGoesNoFurther) {
  for (const std::uint8_t hops : {1, 2}) {
    Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
    graph.set_heard("rf", {{2, 0}, {3, 0}}, 0);
    const Item item{.id = ValueId{.source = 4}, .hops = hops, .part = {}, .content = {}};
    graph.take(2, item, {}, 0);
    const auto items = graph.to_send("rf", 0);
    EXPECT_EQ(items.size(), hops);
    EXPECT_EQ(items.back().hops, hops == 1 ? kHops : 1);
  }
}

TEST(Graph, TheFirstBeaconAfterAStartIsPassedOnThoughItsSequenceWasBefore) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  std::vector<std::uint8_t> passed_on;
  graph.set_heard("rf", {{2, 0}, {3, 0}}, 0);
  for (const std::uint8_t run : {1, 1, 2}) {
    const Item item{
        .id = ValueId{.source = 4, .run = run, .sequence = 1}, .part = {}, .content = {}};
    graph.take(2, item, {}, 0);
    for (const Item& next : graph.to_send("rf", 0)) {
      graph.sent("rf", next);
      if (const auto& whose = std::get<ValueId>(next.id); whose.source == 4) {
        passed_on.push_back(whose.run);
      }
    }
  }
  EXPECT_EQ(passed_on, (std::vector<std::uint8_t>{1, 2}));
}

TEST(Graph, TwoRobotsWithOneNumberAreNoticedByTheirBeaconsAlone) {
  World world;
  world.join("sound", kSound, {1, 2});
  world.run(30);
  World other;
  other.robots.try_emplace(1, 1, 9);
  other.join("sound", kSound, {1});
  World::Robot& reader = world.robots.at(2);
  for (int turn = 0; turn < 20; ++turn) {
    world.run(kSound.turn_s);
    other.now = world.now;
    reader.roster.hear(other.speak(1, other.media[0]), world.now);
  }
  EXPECT_EQ(std::ranges::count_if(reader.log,
                                  [](const std::string& line) {
                                    return line.starts_with("two robots have the number 1");
                                  }),
            1);
  World third;
  third.robots.try_emplace(1, 1, 9);
  third.join("sound", kSound, {1});
  Frame frame = third.speak(1, third.media[0]);
  frame.sender = 2;
  world.robots.at(1).roster.hear(frame, world.now);
  world.robots.at(1).roster.hear(frame, world.now);
  EXPECT_EQ(std::ranges::count(world.robots.at(1).log,
                               "another robot has the number 1 too. Give each robot its own"),
            1);
}
}  // namespace
