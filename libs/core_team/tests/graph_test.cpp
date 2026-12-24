#include "poseidon/core/team/graph.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <string>
#include <tuple>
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
constexpr double kNoticed = (kRadio.turn_s * 7) + 0.1;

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
    OwnLink place(const std::string& medium) {
      return places.try_emplace(medium, OwnLink{places.size()}).first->second;
    }
    std::map<std::string, OwnLink> places;
    std::map<std::string, std::map<std::uint8_t, Neighbour>> near;
    std::map<std::string, std::map<std::uint8_t, std::uint8_t>> their_link;
    std::map<std::string, std::set<std::uint8_t>> present;
    std::map<std::string, std::uint8_t> counts;
  };
  struct Medium {
    std::string name;
    Capacity can;
    std::vector<std::uint8_t> robots;
    std::vector<double> next;
    std::multimap<double, Frame> in_the_air;
  };

  void join(const std::string& name, const Capacity& can,
            const std::vector<std::uint8_t>& numbers) {
    Medium medium{.name = name, .can = can, .robots = numbers, .next = {}, .in_the_air = {}};
    for (const std::uint8_t number : numbers) {
      robots.try_emplace(number, number, 0).first->second.place(name);
      medium.next.push_back(can.turn_s * static_cast<double>(medium.next.size()) /
                            static_cast<double>(numbers.size()));
    }
    media.push_back(medium);
  }
  std::optional<Frame> speak(std::uint8_t number, const Medium& medium) {
    Robot& robot = robots.at(number);
    const OwnLink place = robot.place(medium.name);
    auto items = robot.roster.next_items(now, place, medium.can.frame);
    if (!items) {
      return std::nullopt;
    }
    Frame frame{.sender = number,
                .link = link_in_frame(place),
                .count = ++robot.counts[medium.name],
                .items = *std::move(items)};
    EXPECT_LE(encode(frame).size(), medium.can.frame);
    return frame;
  }
  void tell_heard() {
    for (const Medium& medium : media) {
      for (const std::uint8_t number : medium.robots) {
        if (!robots.contains(number)) {
          continue;
        }
        Robot& robot = robots.at(number);
        std::set<std::uint8_t>& present = robot.present[medium.name];
        std::erase_if(present, [&](std::uint8_t other) {
          return robot.near[medium.name].at(other).is_lost(now, medium.can,
                                                           robot.roster.silent_until(other));
        });
        Ears ears;
        for (const std::uint8_t other : present) {
          ears[other] = {.cost = robot.near[medium.name].at(other).step(),
                         .link = robot.their_link[medium.name][other]};
        }
        robot.roster.set_heard(robot.place(medium.name), ears, now);
      }
    }
  }
  void run(double seconds) {
    constexpr double kTick = 0.1;
    for (const double end = now + seconds; now < end;
         now += kTick) {  // NOLINT(*-float-loop-counter)
      tell_heard();
      std::ranges::for_each(media, [this](Medium& medium) { deliver(medium); });
      for (Medium& medium : media) {
        for (std::size_t at = 0; at < medium.robots.size(); ++at) {
          if (now < medium.next[at] || !robots.contains(medium.robots[at])) {
            continue;
          }
          medium.next[at] += medium.can.turn_s;
          if (const auto frame = speak(medium.robots[at], medium)) {
            if (medium.name == watched) {
              sent.push_back(*frame);
            }
            medium.in_the_air.emplace(now + medium.can.air_s, *frame);
          }
        }
      }
    }
  }
  void deliver(Medium& medium) {
    const auto end = medium.in_the_air.upper_bound(now);
    for (auto each = medium.in_the_air.begin(); each != end; ++each) {
      const Frame& frame = each->second;
      for (const std::uint8_t other : medium.robots) {
        if (other != frame.sender && robots.contains(other) &&
            arrives({.from = frame.sender, .to = other}, medium.name)) {
          Robot& hearer = robots.at(other);
          hearer.near[medium.name][frame.sender].hear(now, medium.can, frame.count);
          hearer.their_link[medium.name][frame.sender] = frame.link;
          hearer.present[medium.name].insert(frame.sender);
          hearer.roster.hear(frame, now - medium.can.air_s);
        }
      }
    }
    medium.in_the_air.erase(medium.in_the_air.begin(), end);
  }
  int next(Hop way) {
    const Ways& ways = robots.at(static_cast<std::uint8_t>(way.from)).roster.ways();
    const auto found = ways.find(static_cast<std::uint8_t>(way.to));
    return found == ways.end() ? 0 : found->second.next;
  }
  int link(Hop way) {
    return robots.at(static_cast<std::uint8_t>(way.from))
        .roster.ways()
        .at(static_cast<std::uint8_t>(way.to))
        .link;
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

TEST(Graph, ALinkThatWorksOneWayIsTakenThatWayAndTheMapStaysStill) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.arrives = [](Hop hop, const std::string&) { return hop.from != 1 || hop.to != 3; };
  world.run(10);
  const auto before = world.robots.at(2).log;
  world.run(300);
  EXPECT_EQ(world.next({1, 3}), 2);
  EXPECT_EQ(world.next({3, 1}), 1);
  EXPECT_EQ(world.robots.at(2).log, before);
  EXPECT_EQ(std::ranges::count(world.robots.at(1).log, "robot 3 is reached through robot 2"), 1);
}

TEST(Graph, TwoLinksThatEachWorkOneWayOppositeWaysHideNobody) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {1, 2});
  world.join("far", kRadio, {2, 3});
  world.join("end", kRadio, {3, 4});
  world.arrives = [](Hop hop, const std::string& medium) {
    return medium == "rf" ? hop.from == 1 : medium != "sound" || hop.from == 2;
  };
  world.run(300);
  EXPECT_EQ(world.next({1, 4}), 2);
  EXPECT_NEAR(world.latency({1, 4}), 3 * kRadioCost, 0.01);
  EXPECT_NEAR(world.latency({4, 1}), (2 * kRadioCost) + kSoundCost, 0.01);
  EXPECT_EQ(world.robots.at(1).roster.ways().at(2).link, 0);
  EXPECT_EQ(world.robots.at(2).roster.ways().at(1).link, 1);
}

TEST(Graph, InARingOfOneWayLinksEachReachesEach) {
  for (const Capacity& can : {kRadio, kSound}) {
    World world;
    world.join("ring", can, {1, 2, 3});
    world.arrives = [](Hop hop, const std::string&) { return hop.to == (hop.from % 3) + 1; };
    world.run(can.turn_s * 100);
    for (const int robot : {1, 2, 3}) {
      const int next = (robot % 3) + 1;
      const int last = (next % 3) + 1;
      EXPECT_EQ(world.next({robot, next}), next);
      EXPECT_EQ(world.next({robot, last}), next);
    }
  }
}

TEST(Graph, ARobotWhoseTransmitterDiesLearnsThatNobodyHearsIt) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.run(15);
  EXPECT_EQ(world.next({1, 3}), 3);
  world.arrives = [](Hop hop, const std::string&) {
    return hop.from != 1 && (hop.from != 2 || hop.to != 1);
  };
  world.run(30);
  EXPECT_EQ(world.next({1, 2}), 0);
  EXPECT_EQ(world.next({1, 3}), 0);
}

TEST(Graph, ABeaconThatIsTooLargeForTheCheapLinkGoesOverAnother) {
  World world;
  world.join("fast", {.frame = 32, .turn_s = 0.2, .air_s = 0.01}, {1, 2});
  world.join("wide", {.frame = 300, .turn_s = 2, .air_s = 0.01}, {1, 2});
  world.join("behind", {.frame = 300, .turn_s = 0.5, .air_s = 0.01},
             {2, 20, 21, 22, 23, 24, 25, 26, 27});
  world.run(100);
  EXPECT_EQ(world.robots.at(1).roster.ways().size(), 9);
}

TEST(Graph, ARobotThatNeverHearsTakesOneSmallFrameInSixteen) {
  World world;
  world.join("sound", kSound, {1, 2, 3, 4});
  world.arrives = [](Hop hop, const std::string&) { return hop.to != 4; };
  world.run(kSound.turn_s * 50);
  world.watched = "sound";
  world.run(kSound.turn_s * 160);
  for (const auto& [number, times] : world.passed_on()) {
    EXPECT_LE(times, 11) << int{number};
  }
}

TEST(Graph, LinksPastTheFourthShareItsNumberAndAllAreUsed) {
  World world;
  for (const std::uint8_t other : {2, 3, 4, 5, 6}) {
    world.join("to" + std::to_string(other), kRadio, {1, other});
  }
  world.run(30);
  for (const auto& [number, robot] : world.robots) {
    EXPECT_EQ(robot.roster.ways().size(), 5) << int{number};
  }
}

TEST(Graph, OfTwoLinksTheBetterOneCounts) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {1, 2});
  world.run(60);
  EXPECT_NEAR(world.latency({1, 2}), kRadioCost, 0.01);
}

TEST(Graph, EachDirectionCostsWhatItsHearerMisses) {
  World world;
  world.join("rf", kRadio, {1, 2});
  int frame = 0;
  world.arrives = [&frame](Hop hop, const std::string&) {
    return hop.from == 1 || ++frame % 5 == 0;
  };
  world.run(120);
  EXPECT_NEAR(world.latency({1, 2}), kRadioCost, 0.01);
  EXPECT_GT(world.latency({2, 1}), 3 * kRadioCost);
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
  world.run(kNoticed);
  for (int second = 0; second < 120; ++second) {
    EXPECT_EQ(world.next({1, 4}), 3) << second;
    EXPECT_EQ(world.next({4, 1}), 3) << second;
    world.run(1);
  }
  EXPECT_EQ(world.next({1, 2}), 0);
  is_up = true;
  world.run(60);
  EXPECT_EQ(world.next({1, 4}), 2);
  EXPECT_EQ(world.robots.at(1).log.back(), "robot 4 is reached through robot 2");
}

TEST(Graph, ADiveThatLeavesOnlySoundIsNoticedAsSoonAsTheRadioIsSilent) {
  for (int start = 0; start < 20; ++start) {
    World world;
    world.join("rf", kRadio, {1, 2});
    world.join("sound", kSound, {1, 2});
    bool is_up = true;
    world.arrives = [&is_up](Hop, const std::string& medium) { return is_up || medium == "sound"; };
    world.run(120 + start);
    is_up = false;
    world.run(kNoticed);
    for (int second = 0; second < 60; ++second) {
      for (const Hop way : {Hop{.from = 1, .to = 2}, Hop{.from = 2, .to = 1}}) {
        ASSERT_EQ(world.next(way), way.to) << start << ", " << second;
        ASSERT_EQ(world.link(way), 1) << start << ", " << second;
        ASSERT_NEAR(world.latency(way), kSoundCost, 0.01) << start << ", " << second;
      }
      world.run(1);
    }
  }
}

TEST(Graph, ADiveIsNoticedAlsoWhereOnlyOneOfTheTwoHadMissedFrames) {
  for (unsigned seed = 0; seed < 20; ++seed) {
    World world;
    world.join("rf", kRadio, {1, 2});
    world.join("sound", kSound, {1, 2});
    bool is_up = true;
    std::mt19937 random{seed};
    world.arrives = [&](Hop hop, const std::string& medium) {
      return medium == "sound" || (is_up && (hop.from == 1 || random() % 2 == 0));
    };
    world.run(120 + (seed * 2.3));
    is_up = false;
    world.run(kRadio.turn_s * 34);
    for (int second = 0; second < 60; ++second) {
      ASSERT_EQ(world.link({1, 2}), 1) << seed << ", " << second;
      ASSERT_EQ(world.link({2, 1}), 1) << seed << ", " << second;
      world.run(1);
    }
  }
}

TEST(Graph, AfterADiveTheSoundThatWorksIsTakenAtOnceAlsoWhereOnlyAThirdRobotHearsTheOther) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("near", kRadio, {1, 2, 3});
  world.join("sound", kSound, {1, 2});
  bool is_up = true;
  world.arrives = [&is_up](Hop hop, const std::string& medium) {
    if (medium == "near") {
      return (hop.from == 2 && hop.to == 3) || (hop.from == 3 && hop.to == 1);
    }
    return medium == "rf" ? is_up : hop.from == 1;
  };
  world.run(120);
  is_up = false;
  world.run(kNoticed + 1);
  for (int second = 0; second < 150; ++second) {
    world.run(1);
    ASSERT_NEAR(world.latency({.from = 1, .to = 2}), kSoundCost, 0.01) << second;
    ASSERT_NEAR(world.latency({.from = 3, .to = 2}), kRadioCost + kSoundCost, 0.01) << second;
  }
}

TEST(Graph, ADirectionThatStillWorksStaysTheLastResortWhileItIsInDoubt) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {2, 3});
  world.join("back", kSound, {1, 3});
  bool is_up = true;
  world.arrives = [&is_up](Hop hop, const std::string& medium) {
    return medium == "back" ? hop.from == 3 : is_up || medium != "rf" || hop.from == 1;
  };
  world.run(300);
  is_up = false;
  for (int second = 0; second < 120; ++second) {
    world.run(1);
    EXPECT_EQ(world.next({1, 2}), 2) << second;
    EXPECT_EQ(world.next({1, 3}), 2) << second;
  }
  EXPECT_NEAR(world.latency({1, 2}), kRadioCost, 0.01);
}

TEST(Graph, AnotherLinkThatIsHeardBetterForAWhilePutsNothingInDoubt) {
  World world;
  world.join("first", kRadio, {1, 2});
  world.join("second", kRadio, {1, 2});
  std::mt19937 random{1};
  world.arrives = [&random](Hop hop, const std::string& medium) {
    return hop.from == 1 ? medium == "first" : random() % 2 == 0;
  };
  world.run(60);
  int on_the_dead_link = 0;
  constexpr int kTurns = 1200;
  for (int turn = 0; turn < kTurns; ++turn) {
    world.run(kRadio.turn_s);
    on_the_dead_link += world.link({.from = 1, .to = 2});
  }
  EXPECT_LT(on_the_dead_link, kTurns / 100);
}

TEST(Graph, OfTwoEqualLinksTheOneLeftIsTakenAtOnce) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  graph.set_heard({0}, {{2, {.cost = 0, .link = 1}}}, 0);
  graph.set_heard({1}, {{2, {.cost = 0, .link = 0}}}, 0);
  graph.take(2, {.id = ValueId{.source = 2, .sequence = 1}, .part = {}, .content = {}},
             {.hears = {{1, {.cost = 0, .link = 0}}}}, 0);
  EXPECT_EQ(graph.ways().at(2).link, 0);
  EXPECT_TRUE(graph.set_heard({0}, {}, 10));
  EXPECT_EQ(graph.ways().at(2).link, 1);
}

TEST(Graph, ALinkThatIsNoLongerHeardPutsNothingInDoubtThatWasSaidOfAnother) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  graph.set_heard({0}, {{3, {}}}, 0);
  graph.set_heard({1}, {{2, {.cost = 6}}}, 0);
  const auto say = [&](std::uint8_t robot, const Ears& hears) {
    graph.take(3, {.id = ValueId{.source = robot, .sequence = 1}, .part = {}, .content = {}},
               {.hears = hears}, 0);
  };
  say(2, {{1, {.cost = 0, .link = 0}}});
  say(3, {{1, {}}, {2, {}}});
  const Way before = graph.ways().at(2);
  graph.set_heard({1}, {}, 10);
  EXPECT_EQ(graph.ways().at(2), before);
}

TEST(Graph, ADoubtLastsWhileTheRobotThatLostTheLinkSaysSoAgain) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  graph.set_heard({0}, {{2, {}}, {3, {}}}, 0);
  std::uint16_t sequence = 0;
  const auto say = [&](std::uint8_t robot, const Ears& hears, double written) {
    graph.take(robot,
               {.id = ValueId{.source = robot, .sequence = ++sequence}, .part = {}, .content = {}},
               {.hears = hears}, written);
  };
  say(2, {{1, {}}, {3, {}}}, 0);
  say(3, {{2, {}}}, 0);
  EXPECT_NEAR(graph.ways().at(3).latency_s, 2 * kRadioCost, 0.01);
  say(2, {{1, {}}}, 10);
  say(2, {{1, {}}}, 11);
  graph.forget(9);
  EXPECT_GT(graph.ways().at(3).latency_s, 1000);
}

TEST(Graph, ALinkThatBreaksFurtherOnIsNoticedByAllWhoSentThatWay) {
  for (const std::vector<std::uint8_t>& with_sound :
       std::vector<std::vector<std::uint8_t>>{{1, 3}, {1, 2, 3}}) {
    World world;
    world.join("near", kRadio, {1, 2});
    world.join("rf", kRadio, {2, 3});
    world.join("sound", kSound, with_sound);
    bool is_up = true;
    world.arrives = [&is_up](Hop, const std::string& medium) { return is_up || medium != "rf"; };
    world.run(120);
    EXPECT_EQ(world.next({1, 3}), 2);
    EXPECT_EQ(world.next({3, 1}), 2);
    is_up = false;
    world.run(kNoticed + kRadio.turn_s);
    for (int second = 0; second < 60; ++second) {
      EXPECT_EQ(world.next({1, 3}), 3) << second;
      EXPECT_EQ(world.next({3, 1}), 1) << second;
      EXPECT_EQ(world.next({2, 3}), with_sound.size() == 2 ? 1 : 3) << second;
      world.run(1);
    }
  }
}

TEST(Graph, ARadioLeftWithOneDirectionIsUsedAgainOnceItsHearerSaysSo) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("sound", kSound, {1, 2});
  bool is_up = true;
  world.arrives = [&is_up](Hop hop, const std::string& medium) {
    return is_up || medium == "sound" || hop.from == 1;
  };
  world.run(120);
  is_up = false;
  world.run(kNoticed);
  EXPECT_EQ(world.link({1, 2}), 1);
  EXPECT_EQ(world.link({2, 1}), 1);
  world.run(120);
  EXPECT_EQ(world.link({1, 2}), 0);
  EXPECT_EQ(world.link({2, 1}), 1);
}

TEST(Graph, ALinkThatLosesMostOfOneDirectionLeavesTheWaysCalm) {
  double changes = 0;
  constexpr unsigned kTeams = 4;
  for (unsigned seed = 0; seed < kTeams; ++seed) {
    World world;
    world.join("rf", kRadio, {1, 2, 3});
    std::mt19937 random{seed};
    world.arrives = [&random](Hop hop, const std::string&) {
      return hop.from != 3 || hop.to != 1 || random() % 10 >= 7;
    };
    const auto said = [&world] {
      std::size_t lines = 0;
      for (const auto& [number, robot] : world.robots) {
        lines += robot.log.size();
      }
      return static_cast<double>(lines);
    };
    world.run(120);
    const double before = said();
    world.run(1800);
    changes += said() - before;
  }
  EXPECT_LE(changes / kTeams, 25);
}

TEST(Graph, ARobotThatFallsSilentIsOutOfReachForAll) {
  World world;
  world.join("rf", kRadio, {1, 2});
  world.join("far", kRadio, {2, 3});
  world.run(10);
  EXPECT_EQ(world.next({1, 3}), 2);
  world.robots.erase(3);
  world.run(3.5);
  EXPECT_EQ(world.next({1, 3}), 0);
  EXPECT_EQ(world.robots.at(1).log.back(), "robot 3 is out of reach");
}

struct SilentMiddle : testing::Test {
  SilentMiddle() {
    world.join("rf", kRadio, {1, 2, 3});
    world.join("sound", kSound, {1, 3});
    world.arrives = [this](Hop hop, const std::string& medium) {
      return medium == "sound" || (hop.from + hop.to != 4 && (hop.from != 2 || !is_unheard));
    };
    world.run(60);
    EXPECT_EQ(world.next({1, 3}), 2);
  }
  void go_silent(std::optional<double> seconds) {
    world.robots.at(2).roster.set_silence(
        seconds.transform([this](double length) { return world.now + length; }), world.now);
  }
  Peer middle(std::uint8_t reader) {
    return world.robots.at(reader).roster.peers(world.now).at(reader == 1 ? 0 : 1);
  }
  World world;
  bool is_unheard = false;
};

TEST_F(SilentMiddle, ASilentRobotIsInReachAndNothingIsSentThroughIt) {
  go_silent(600);
  world.run(1);
  world.watched = "rf";
  world.run(500);
  EXPECT_EQ(world.passed_on().count(2), 0);
  EXPECT_FALSE(std::ranges::contains(world.sent, 2, &Frame::sender));
  for (const std::uint8_t reader : {1, 3}) {
    EXPECT_EQ(world.next({reader, 2}), 2);
    EXPECT_EQ(world.next({reader, 4 - reader}), 4 - reader);
    EXPECT_NEAR(middle(reader).speaks_in_s.value_or(0), 99, 30);
    EXPECT_TRUE(middle(reader).path && middle(reader).direct);
    EXPECT_GT(middle(reader).silent_s, 490);
  }
  go_silent(std::nullopt);
  world.run(3);
  EXPECT_EQ(world.next({1, 3}), 2);
  EXPECT_EQ(middle(1).speaks_in_s, std::nullopt);
  const auto& log = world.robots.at(1).log;
  EXPECT_EQ(std::ranges::count(log, "robot 2 speaks again"), 1);
  EXPECT_FALSE(std::ranges::contains(log, "robot 2 is out of reach"));
}

TEST_F(SilentMiddle, ASilentRobotGoesOnHearing) {
  go_silent(600);
  world.run(5);
  world.robots.at(1).roster.set_mission(MissionState::Recovering, world.now);
  world.run(5);
  EXPECT_EQ(world.robots.at(2).roster.peers(world.now).at(0).mission, MissionState::Recovering);
}

TEST_F(SilentMiddle, OneWhoseTimeIsOverAndThatNobodyHearsIsOutOfReach) {
  go_silent(60);
  world.run(1);
  is_unheard = true;
  world.run(58);
  EXPECT_EQ(world.next({1, 2}), 2);
  world.run(40);
  EXPECT_EQ(world.next({1, 2}), 0);
  EXPECT_EQ(middle(1).speaks_in_s, std::nullopt);
  EXPECT_EQ(world.robots.at(1).log.back(), "robot 2 is out of reach");
}

TEST_F(SilentMiddle, ASilenceIsOverForAllWhenItsTimeIsAlsoWhileTheCommandStillStands) {
  const double until = world.now + 60;
  while (world.now < until + 1.9) {
    world.robots.at(2).roster.set_silence(until, world.now);
    world.run(0.1);
  }
  EXPECT_EQ(world.robots.at(2).log.back(), "speaks again");
  EXPECT_EQ(middle(1).speaks_in_s, std::nullopt);
  const auto& log = world.robots.at(1).log;
  EXPECT_EQ(std::ranges::count(log, "robot 2 speaks again"), 1);
  EXPECT_EQ(std::ranges::count_if(
                log, [](const auto& line) { return line.starts_with("robot 2 goes silent"); }),
            1);
}

TEST_F(SilentMiddle, ALastWordWhoseTimeIsOverIsNoLongerRepeatedNorNewsToALateRobot) {
  go_silent(60);
  world.run(5);
  world.robots.erase(2);
  world.run(200);
  world.join("late", kRadio, {1, 4});
  world.watched = "late";
  world.run(60);
  int told = 0;
  for (const Frame& frame : world.sent) {
    told += static_cast<int>(std::ranges::count_if(
        frame.items, [](const Item& item) { return std::get<ValueId>(item.id).source == 2; }));
  }
  EXPECT_LE(told, 2);
  for (const std::string& line : world.robots.at(4).log) {
    EXPECT_FALSE(line.starts_with("robot 2 goes silent")) << line;
  }
}

TEST(Graph, ARobotThatDiesBesideASilentOneIsOutOfReachAsFastAsEver) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.run(10);
  world.robots.at(2).roster.set_silence(world.now + 600, world.now);
  world.run(2);
  world.robots.erase(3);
  world.run(3.5);
  EXPECT_EQ(world.next({1, 3}), 0);
  EXPECT_EQ(world.next({1, 2}), 2);
}

TEST_F(SilentMiddle, OneThatIsSilentOnceMoreSaysANewLastWord) {
  go_silent(30);
  world.run(20);
  go_silent(30);
  world.run(25);
  EXPECT_EQ(world.next({1, 2}), 2);
  EXPECT_GT(middle(1).speaks_in_s.value_or(0), 1);
}

TEST(Graph, ALastWordThatOneRobotMissesReachesItThroughTheOthers) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.run(10);
  world.arrives = [](Hop hop, const std::string&) { return hop.to != 3; };
  world.robots.at(2).roster.set_silence(world.now + 600, world.now);
  world.run(10);
  world.arrives = [](Hop, const std::string&) { return true; };
  world.run(10);
  const auto peers = world.robots.at(3).roster.peers(world.now);
  EXPECT_GT(peers.at(1).speaks_in_s.value_or(0), 550);
  EXPECT_NEAR(peers.at(1).path.value_or(Path{}).latency_s, kRadioCost, 0.01);
}

TEST(Graph, ALastWordHeardFromAThirdRobotHoldsAlsoWhenThatOneIsGone) {
  World world;
  world.join("rf", kRadio, {1, 2, 3});
  world.run(10);
  world.arrives = [](Hop hop, const std::string&) { return hop.to != 3; };
  world.robots.at(2).roster.set_silence(world.now + 100, world.now);
  world.run(10);
  world.arrives = [](Hop, const std::string&) { return true; };
  world.run(10);
  world.robots.erase(1);
  world.run(70);
  EXPECT_EQ(world.next({3, 1}), 0);
  EXPECT_EQ(world.next({3, 2}), 2);
  world.robots.erase(2);
  world.run(15);
  EXPECT_EQ(world.next({3, 2}), 0);
  EXPECT_EQ(world.robots.at(3).log.back(), "robot 2 is out of reach");
}

TEST(Graph, OnASlowLinkTheOthersPassABeaconOnInOneFrameOfSixteenOnly) {
  World world;
  constexpr Capacity kSmall{.frame = 32, .turn_s = 0.5, .air_s = 0.01};
  world.join("rf", kSmall, {1, 2, 3, 4, 5, 6});
  world.join("sound", kSound, {6, 7});
  world.run(60);
  world.watched = "rf";
  world.run(96);
  const auto times = world.passed_on();
  for (const std::uint8_t other : {1, 2, 3, 4, 5}) {
    EXPECT_EQ(times.at(other), 12) << int{other};
  }
  EXPECT_NEAR(times.at(6), 12 + 10, 2);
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

struct RandomTeam {
  explicit RandomTeam(unsigned seed) : random{seed}, size{3 + below(6)} {
    const int count = 1 + below(3);
    for (int medium = 0; medium < count; ++medium) {
      add("m" + std::to_string(medium));
    }
    world.arrives = [this](Hop hop, const std::string& medium) {
      return !dead.contains({hop.from, hop.to, medium});
    };
  }
  int below(int end) { return static_cast<int>(random() % static_cast<unsigned>(end)); }
  void add(const std::string& name) {
    std::vector<std::uint8_t> members;
    for (int robot = 1; robot <= size; ++robot) {
      if (below(3) > 0) {
        members.push_back(static_cast<std::uint8_t>(robot));
      }
    }
    constexpr Capacity kSlow{.frame = 32, .turn_s = 3, .air_s = 0.7};
    world.join(name, below(2) == 0 ? kRadio : kSlow, members);
  }
  void break_links() {
    dead.clear();
    for (const auto& medium : world.media) {
      for (const std::uint8_t from : medium.robots) {
        for (const std::uint8_t other : medium.robots) {
          const int kind = from < other ? below(10) : 9;
          if (kind < 7) {
            dead.insert({from, other, medium.name});
          }
          if (kind < 4 || kind == 7) {
            dead.insert({other, from, medium.name});
          }
        }
      }
    }
  }
  std::map<int, std::map<int, double>> heard() {
    std::map<int, std::map<int, double>> all;
    for (auto& [number, robot] : world.robots) {
      for (const auto& medium : world.media) {
        for (const auto& [other, neighbour] : robot.near[medium.name]) {
          if (!robot.present[medium.name].contains(other)) {
            continue;
          }
          const double cost = cost_of(neighbour.step());
          double& least = all[number].try_emplace(other, cost).first->second;
          least = std::min(least, cost);
        }
      }
    }
    return all;
  }
  std::set<int> heard_of(int from) {
    const auto hears = heard();
    std::set<int> all{from};
    for (int round = 0; round < size; ++round) {
      for (const int hearer : std::set<int>{all}) {
        if (hears.contains(hearer) && (hearer == from || hearer != silent)) {
          const auto speakers = hears.at(hearer) | std::views::keys;
          all.insert(speakers.begin(), speakers.end());
        }
      }
    }
    return all;
  }
  std::map<int, double> shortest(int from) {
    const auto hears = heard();
    const std::set<int> in_force = heard_of(from);
    std::map<int, double> costs{{from, 0}};
    for (int round = 0; round < size; ++round) {
      for (const auto& [hearer, speakers] : hears) {
        for (const auto& [speaker, cost] : speakers) {
          if (in_force.contains(hearer) && costs.contains(speaker) &&
              (speaker == from || speaker != silent)) {
            double& least = costs.try_emplace(hearer, 1e9).first->second;
            least = std::min(least, costs.at(speaker) + cost);
          }
        }
      }
    }
    costs.erase(from);
    return costs;
  }
  int hops(Hop trip) {
    int count = 0;
    while (trip.from != trip.to && count <= size) {
      World::Robot& robot = world.robots.at(static_cast<std::uint8_t>(trip.from));
      const Way way = robot.roster.ways().at(static_cast<std::uint8_t>(trip.to));
      const bool is_delivered = std::ranges::any_of(robot.places, [&](const auto& each) {
        return link_in_frame(each.second) == way.link && robot_is_on(way.next, each.first) &&
               !dead.contains({trip.from, way.next, each.first});
      });
      EXPECT_TRUE(is_delivered) << trip.from << " to " << int{way.next};
      trip.from = way.next;
      ++count;
    }
    return count;
  }
  bool robot_is_on(std::uint8_t number, const std::string& medium) {
    return world.robots.at(number).places.contains(medium);
  }

  std::mt19937 random;
  int size;
  int silent = 0;
  World world;
  std::set<std::tuple<int, int, std::string>> dead;
};

TEST(Graph, RandomTeamsFindTheShortestWaysWithoutLoopsAlsoWhenLinksChangeOrOneIsSilent) {
  constexpr double kRest = 200;
  std::size_t found = 0;
  const auto look = [&found](RandomTeam& team, unsigned seed) {
    for (auto& [number, robot] : team.world.robots) {
      const auto shortest = team.shortest(number);
      const Ways& ways = robot.roster.ways();
      EXPECT_EQ(ways.size(), shortest.size()) << "seed " << seed << ", robot " << int{number};
      for (const auto& [other, way] : ways) {
        ++found;
        ASSERT_TRUE(shortest.contains(other)) << "seed " << seed;
        EXPECT_NEAR(way.latency_s, shortest.at(other), 1e-6) << "seed " << seed;
        EXPECT_TRUE(int{number} == team.silent ||
                    team.hops({.from = number, .to = other}) <= team.size)
            << "seed " << seed;
      }
    }
  };
  for (unsigned seed = 0; seed < 30; ++seed) {
    RandomTeam team{seed};
    team.world.run(20);
    team.break_links();
    team.world.run(20);
    team.break_links();
    team.world.run(kRest);
    look(team, seed);
    for (auto& [number, robot] : team.world.robots) {
      const auto heard_of = team.heard_of(number);
      for (const Peer& peer : robot.roster.peers(team.world.now)) {
        EXPECT_EQ(peer.silent_s < kRest / 2, heard_of.contains(static_cast<int>(peer.number)))
            << "seed " << seed << ", robot " << int{number} << " of " << peer.number;
      }
    }
    if (team.world.robots.empty()) {
      continue;
    }
    auto& [number, robot] = *std::next(team.world.robots.begin(),
                                       team.below(static_cast<int>(team.world.robots.size())));
    team.silent = number;
    robot.roster.set_silence(team.world.now + (2 * kRest), team.world.now);
    team.world.run(kRest);
    look(team, seed);
  }
  EXPECT_GT(found, 200);
}

TEST(Graph, ARobotThatHasSentNoBeaconIsNotReachedYet) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  graph.set_heard({0}, {{2, {}}}, 0);
  EXPECT_TRUE(graph.ways().empty());
  const Item item{.id = ValueId{.source = 2}, .part = {}, .content = {}};
  graph.take(2, item, {.hears = {{1, {}}}}, 0);
  EXPECT_EQ(graph.ways().at(2).next, 2);
}

TEST(Graph, AWordFromBeforeTheHearerCouldNoticeTheLossDoesNotBringTheLinkBack) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  std::uint16_t sequence = 0;
  const auto link_after_word_of = [&](double written) {
    graph.take(2, {.id = ValueId{.source = 2, .sequence = ++sequence}, .part = {}, .content = {}},
               {.hears = {{1, {.cost = 0, .link = 0}}}}, written);
    return graph.ways().at(2).link;
  };
  graph.set_heard({0}, {{2, {.cost = 0, .link = 0}}}, 0);
  graph.set_heard({1}, {{2, {.cost = 6, .link = 1}}}, 0);
  EXPECT_EQ(link_after_word_of(0), 0);
  graph.set_heard({0}, {}, 10);
  EXPECT_EQ(graph.ways().at(2).link, 1);
  EXPECT_EQ(link_after_word_of(10.5), 1);
  EXPECT_EQ(link_after_word_of(11), 0);
}

TEST(Graph, AfterADiveTheBeaconsForTheOtherLeaveTheDeadLinkWithTheWay) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  std::uint16_t sequence = 0;
  const auto say = [&](std::uint8_t robot, const Ears& hears, double written) {
    graph.take(robot,
               {.id = ValueId{.source = robot, .sequence = ++sequence}, .part = {}, .content = {}},
               {.hears = hears}, written);
  };
  const auto is_first_on = [&](std::size_t link) {
    return std::ranges::any_of(graph.to_send({link}, 10).news, [](const Item& item) {
      return std::get<ValueId>(item.id).source == 3;
    });
  };
  graph.set_heard({0}, {{2, {.cost = 0, .link = 0}}, {3, {}}}, 0);
  graph.set_heard({1}, {{2, {.cost = 6, .link = 1}}}, 0);
  say(2, {{1, {.cost = 0, .link = 0}}}, 0);
  say(3, {{1, {}}}, 0);
  EXPECT_TRUE(is_first_on(0));
  EXPECT_FALSE(is_first_on(1));
  graph.set_heard({0}, {{3, {}}}, 10);
  EXPECT_EQ(graph.ways().at(2).link, 1);
  EXPECT_FALSE(is_first_on(0));
  EXPECT_TRUE(is_first_on(1));
}

TEST(Graph, ARobotThatIsReplacedTakesTheDoubtsAboutItsLinksWithIt) {
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
  graph.set_heard({0}, {{3, {}}}, 0);
  std::uint16_t sequence = 0;
  const auto say = [&](std::uint8_t robot, const Ears& hears) {
    graph.take(robot,
               {.id = ValueId{.source = robot, .sequence = ++sequence}, .part = {}, .content = {}},
               {.hears = hears}, 0);
  };
  say(2, {{1, {}}, {3, {}}});
  say(3, {{1, {}}, {2, {}}});
  EXPECT_EQ(graph.ways().size(), 2);
  say(2, {{1, {}}});
  EXPECT_TRUE(graph.forget(2));
  EXPECT_EQ(graph.ways().size(), 1);
}

struct Between : testing::Test {
  Between() {
    graph.set_heard({0}, {{2, {}}, {3, {}}}, 0);
    for (const std::uint8_t robot : {2, 3}) {
      graph.take(robot, {.id = ValueId{.source = robot}, .part = {}, .content = {}},
                 {.hears = {{1, {}}}}, 0);
    }
  }
  std::vector<Item> passed_on(const Item& item) {
    graph.take(2, item, {}, 0);
    BeaconsToSend beacons = graph.to_send({0}, 0);
    std::vector<Item> items = std::move(beacons.news);
    std::ranges::move(beacons.repeats, std::back_inserter(items));
    std::erase_if(items, [](const Item& each) { return std::get<ValueId>(each.id).source != 4; });
    for (const Item& each : items) {
      graph.sent({0}, each);
    }
    return items;
  }
  Graph graph{{.number = 1, .id = {}, .name = "", .operators = {}}};
};

TEST_F(Between, ABeaconThatHasCrossedAllItsLinksGoesNoFurther) {
  Item item{.id = ValueId{.source = 4, .sequence = 1}, .hops = 1, .part = {}, .content = {}};
  EXPECT_TRUE(passed_on(item).empty());
  item = {.id = ValueId{.source = 4, .sequence = 2}, .hops = 2, .part = {}, .content = {}};
  const auto items = passed_on(item);
  ASSERT_EQ(items.size(), 1);
  EXPECT_EQ(items[0].hops, 1);
}

TEST_F(Between, TheFirstBeaconAfterAStartIsPassedOnThoughItsSequenceWasBefore) {
  std::vector<std::size_t> times;
  for (const std::uint8_t run : {1, 1, 2}) {
    times.push_back(
        passed_on(
            {.id = ValueId{.source = 4, .run = run, .sequence = 1}, .part = {}, .content = {}})
            .size());
  }
  EXPECT_EQ(times, (std::vector<std::size_t>{1, 0, 1}));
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
    reader.roster.hear(other.speak(1, other.media[0]).value_or(Frame{}), world.now);
  }
  EXPECT_EQ(std::ranges::count_if(reader.log,
                                  [](const std::string& line) {
                                    return line.starts_with("two robots have the number 1");
                                  }),
            1);
  World third;
  third.robots.try_emplace(1, 1, 9);
  third.join("sound", kSound, {1});
  Frame frame = third.speak(1, third.media[0]).value_or(Frame{});
  frame.sender = 2;
  world.robots.at(1).roster.hear(frame, world.now);
  world.robots.at(1).roster.hear(frame, world.now);
  EXPECT_EQ(std::ranges::count(world.robots.at(1).log,
                               "another robot has the number 1 too. Give each robot its own"),
            1);
}
}  // namespace
