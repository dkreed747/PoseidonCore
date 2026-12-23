#include "poseidon/core/api/exchange.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace {
using namespace poseidon::api;
using namespace std::chrono_literals;
using Turn = Exchange::Turn;

// An exchange, and what each piece of work done so far wrote down.
struct ExchangeTest : testing::Test {
  ExchangeTest() { exchange.publish({}, std::make_shared<msg::GetMissionStateReply>(), nullptr); }
  bool ask(const std::string& name, Turn turn, std::size_t operation = 0, std::size_t bytes = 0) {
    return exchange.receive({.operation = operation,
                             .bytes = bytes,
                             .turn = turn,
                             .principal = name,
                             .answer = [this, name](std::uint64_t stops) {
                               said.push_back(name);
                               stops_seen = stops;
                             }});
  }
  Order order(const std::string& name, Command command, std::uint64_t stops = 0) {
    return {.command = std::move(command),
            .principal = name,
            .stops = stops,
            .finish =
                [this, name](const Taken& outcome) {
                  said.push_back(name);
                  last = outcome;
                },
            .taken = {}};
  }
  // Does all the work there is, as the API thread would.
  std::vector<std::string> work() {
    said.clear();
    while (auto next = exchange.next({}, 0ms)) {
      (*next)();
    }
    return said;
  }
  // What the tick takes until there is nothing, by who gave it. It hands all of it back.
  std::vector<std::string> tick() {
    std::vector<std::string> givers;
    std::vector<Order> taken;
    while (auto next = exchange.take()) {
      givers.push_back(next->principal);
      taken.push_back(*std::move(next));
    }
    exchange.publish(std::move(taken), nullptr, nullptr);
    return givers;
  }
  using Names = std::vector<std::string>;

  Exchange exchange;
  Names said;
  std::uint64_t stops_seen = 0;
  Taken last;
};

TEST_F(ExchangeTest, AReadNeverWaitsForTheTickAndACommandWaitsForTheOneBefore) {
  EXPECT_TRUE(ask("edit", Turn::Command));
  EXPECT_TRUE(ask("read", Turn::Any));
  EXPECT_TRUE(ask("control", Turn::First));
  exchange.send(order("start", Start{}));
  EXPECT_EQ(work(), (Names{"control", "read"}));
  EXPECT_EQ(tick(), Names{"start"});
  EXPECT_EQ(work(), (Names{"start", "edit"}));
  // One nobody waits for, a change of control, holds up nothing.
  exchange.send({.command = Handoff{}, .principal = "handoff", .finish = {}, .taken = {}});
  EXPECT_TRUE(ask("edit", Turn::Command));
  EXPECT_EQ(work(), Names{"edit"});
  EXPECT_EQ(tick(), Names{"handoff"});
  EXPECT_EQ(work(), Names{});
}

// A lease does not lapse because the API thread is busy, or because there is no room.
TEST_F(ExchangeTest, TheHolderIsHeardWhenItsRequestArrivesAndNotWhenItIsAnswered) {
  using Time = std::chrono::steady_clock::time_point;
  EXPECT_TRUE(ask("holder", Turn::Any));
  EXPECT_EQ(exchange.heard("holder"), Time{});  // nobody asked about it yet
  EXPECT_TRUE(ask("other", Turn::Any));
  EXPECT_EQ(exchange.heard("holder"), Time{});
  EXPECT_TRUE(ask("holder", Turn::Any));
  Time last = exchange.heard("holder");
  EXPECT_NE(last, Time{});
  while (ask("other", Turn::Any)) {
  }
  EXPECT_FALSE(ask("holder", Turn::Any));
  EXPECT_GT(exchange.heard("holder"), last);
  last = exchange.heard("holder");
  exchange.stop(order("holder", Stop{}));
  EXPECT_GT(exchange.heard("holder"), last);
  EXPECT_EQ(exchange.heard("other"), Time{});
}

// No tick for so long: then what the holder sent may wait where nobody has looked yet.
TEST_F(ExchangeTest, TheHolderCountsAsHeardWhenTheCoreStoodStill) {
  EXPECT_EQ(exchange.heard("holder"), std::chrono::steady_clock::time_point{});
  EXPECT_TRUE(ask("holder", Turn::Any));
  const auto last = exchange.heard("holder");
  exchange.publish({}, nullptr, nullptr);
  EXPECT_EQ(exchange.heard("holder"), last);
  std::this_thread::sleep_for(1100ms);
  exchange.publish({}, nullptr, nullptr);  // whether the tick or the API thread wakes first
  const auto woken = exchange.heard("holder");
  EXPECT_GT(woken, last + 1s);
  EXPECT_EQ(exchange.heard("holder"), woken);
}

TEST(Exchange, AnswersNoRequestBeforeTheFirstTickHasEnded) {
  Exchange exchange;
  for (const Turn turn : {Turn::First, Turn::Any, Turn::Command}) {
    EXPECT_TRUE(exchange.receive({.turn = turn, .principal = {}, .answer = [](std::uint64_t) {}}));
  }
  std::jthread late{[&exchange] {
    std::this_thread::sleep_for(20ms);
    EXPECT_TRUE(exchange.receive({.principal = {}, .answer = [](std::uint64_t) {}}));
  }};
  EXPECT_FALSE(exchange.next({}, 100ms));  // nor one that comes while the API thread waits
  exchange.publish({}, std::make_shared<msg::GetMissionStateReply>(), nullptr);
  for (int count = 0; count < 4; ++count) {
    EXPECT_TRUE(exchange.next({}, 0ms));
  }
}

TEST_F(ExchangeTest, AStopGoesFirstAndAStartFromBeforeItNeverHappens) {
  EXPECT_TRUE(ask("before", Turn::Any));
  exchange.send(order("edit", Edit{}));
  exchange.send(order("start", Start{}));
  exchange.stop(order("stop", Stop{}));
  EXPECT_EQ(work(), Names{"before"});
  EXPECT_EQ(stops_seen, 0);  // though its turn came after the stop
  EXPECT_EQ(tick(), (Names{"stop", "edit"}));
  EXPECT_EQ(work(), (Names{"start", "stop", "edit"}));
  EXPECT_TRUE(ask("after", Turn::Any));
  EXPECT_EQ(work(), Names{"after"});
  EXPECT_EQ(stops_seen, 1);
  exchange.send(order("start", Start{}, 1));
  EXPECT_EQ(tick(), Names{"start"});
}

TEST_F(ExchangeTest, TheClientOfAnOvertakenStartIsToldWhy) {
  exchange.stop(order("stop", Stop{}));
  exchange.send(order("start", Start{}));
  EXPECT_TRUE(exchange.take());
  EXPECT_FALSE(exchange.take());
  EXPECT_EQ(work(), Names{"start"});
  EXPECT_EQ(last.code, msg::RESULT_CODE_STOPPED);
  Order unwatched = order("start", Start{});
  unwatched.finish = {};
  exchange.send(std::move(unwatched));
  EXPECT_FALSE(exchange.take());
  EXPECT_EQ(work(), Names{});
}

// The order that waited behind the stop is still under way.
TEST_F(ExchangeTest, AStopThatIsDoneLetsNoCommandGoAhead) {
  exchange.send(order("edit", Edit{}));
  exchange.stop(order("stop", Stop{}));
  EXPECT_TRUE(ask("next", Turn::Command));
  std::vector<Order> taken;
  if (auto stop = exchange.take()) {
    taken.push_back(*std::move(stop));
  }
  exchange.publish(std::move(taken), nullptr, nullptr);
  EXPECT_EQ(work(), Names{"stop"});
  EXPECT_EQ(tick(), Names{"edit"});
  EXPECT_EQ(work(), (Names{"edit", "next"}));
}

TEST_F(ExchangeTest, RefusesARequestTooManyAndStillTakesOtherOperationsAndStops) {
  for (std::size_t count = 0; count < Exchange::kMaxWaiting; ++count) {
    EXPECT_TRUE(ask("edit", Turn::Command, 1));
  }
  EXPECT_FALSE(ask("edit", Turn::Command, 1));
  EXPECT_TRUE(ask("save", Turn::Command, 2, Exchange::kMaxBytes));
  EXPECT_FALSE(ask("large", Turn::Command, 3, 1));
  EXPECT_TRUE(ask("control", Turn::First, 4, 1));  // to take control from who sent all these
  EXPECT_TRUE(ask("read", Turn::Any, 5, 1));
  exchange.stop(order("stop", Stop{}));
  EXPECT_EQ(tick(), Names{"stop"});
  EXPECT_EQ(work().size(), Exchange::kMaxWaiting + 4);
  EXPECT_TRUE(ask("edit", Turn::Command, 1));  // there is room again
}

// To drop a query is to send on its link, so it must not happen while the tick could wait for it.
TEST_F(ExchangeTest, DropsAllThatWaitsOnceClosedAndNotUnderItsLock) {
  std::future<void> look;
  bool unlocked = false;
  std::shared_ptr<void> query{nullptr, [this, &look, &unlocked](std::nullptr_t) {
                                look = std::async(std::launch::async,
                                                  [this] { (void)exchange.snapshot(); });
                                unlocked = look.wait_for(5s) == std::future_status::ready;
                              }};
  exchange.send(order("done", Edit{}));
  tick();
  exchange.send(order("sent", Edit{}));
  exchange.stop(order("stop", Stop{}));
  EXPECT_TRUE(
      exchange.receive({.principal = {}, .answer = [held = std::move(query)](std::uint64_t) {}}));
  exchange.close();
  EXPECT_TRUE(unlocked);
  EXPECT_EQ(work(), Names{});

  EXPECT_FALSE(ask("late", Turn::Any));
  exchange.stop(order("late", Stop{}));
  exchange.send(order("late", Edit{}));
  EXPECT_EQ(tick(), Names{});
  std::vector<Order> taken;
  taken.push_back(order("late", Edit{}));
  exchange.publish(std::move(taken), nullptr, nullptr);
  EXPECT_EQ(work(), Names{});
}

// More stops than can be told of. The last still stops, and the reads get their turn.
TEST_F(ExchangeTest, AFloodOfStopsAllStopAndHoldUpNoRead) {
  for (std::size_t count = 0; count < Exchange::kMaxReplies + 1; ++count) {
    exchange.stop(order("stop", Stop{}));
  }
  EXPECT_EQ(tick().size(), Exchange::kMaxReplies + 1);
  EXPECT_TRUE(ask("read", Turn::Any));
  const Names done = work();
  EXPECT_EQ(done.size(), Exchange::kMaxReplies + 1);  // all but one stop, and the read
  EXPECT_EQ(done.at(1), "read");
  exchange.send(order("start", Start{}));
  EXPECT_EQ(tick(), Names{});  // the stop nobody was told of counts too
}

// What its client sent is held until a stop is answered.
TEST_F(ExchangeTest, StopsForAStopTooLargeToHoldAndLetsGoOfIt) {
  for (const char* name : {"first", "second", "third"}) {
    Order large = order(name, Stop{});
    large.bytes = Exchange::kMaxBytes / 2;
    exchange.stop(std::move(large));
  }
  EXPECT_EQ(tick(), (Names{"first", "second", "third"}));
  EXPECT_EQ(work(), (Names{"first", "second"}));
}

TEST_F(ExchangeTest, AReplyComesAfterTheSnapshotOfItsTick) {
  exchange.send(order("start", Start{}));
  std::vector<Order> taken;
  while (auto next = exchange.take()) {
    taken.push_back(*std::move(next));
  }
  EXPECT_EQ(work(), Names{});  // taken, and the tick has not ended
  auto snapshot = std::make_shared<msg::GetMissionStateReply>();
  snapshot->mutable_summary()->set_library_id(7);
  exchange.publish(std::move(taken), std::move(snapshot), nullptr);
  EXPECT_EQ(exchange.snapshot()->summary().library_id(), 7);
  EXPECT_TRUE(ask("read", Turn::Any));
  EXPECT_EQ(work(), (Names{"start", "read"}));
  exchange.publish({}, nullptr, nullptr);  // a tick that changed nothing
  EXPECT_EQ(exchange.snapshot()->summary().library_id(), 7);
}

TEST_F(ExchangeTest, WakesTheApiThreadForAllItHasToDoAndForItsEnd) {
  const auto wakes = [this](const std::function<void()>& happens) {
    std::promise<bool> woken;
    std::jthread api{[this, &woken](const std::stop_token& ended) {
      woken.set_value(exchange.next(ended, 1h).has_value());
    }};
    std::this_thread::sleep_for(50ms);  // so that it waits
    happens();
    std::future<bool> work = woken.get_future();
    return work.wait_for(5s) == std::future_status::ready && work.get();
  };
  EXPECT_TRUE(wakes([this] { EXPECT_TRUE(ask("read", Turn::Any)); }));
  exchange.send(order("edit", Edit{}));
  EXPECT_TRUE(wakes([this] { tick(); }));
  exchange.send(order("start", Start{}));
  exchange.stop(order("stop", Stop{}));
  EXPECT_TRUE(exchange.take());                                   // the stop, and then
  EXPECT_TRUE(wakes([this] { EXPECT_FALSE(exchange.take()); }));  // the start that it overtook

  std::promise<void> over;
  std::jthread idle{[this, &over](const std::stop_token& ended) {
    EXPECT_FALSE(exchange.next(ended, 1h));
    EXPECT_TRUE(ask("read", Turn::Any));
    EXPECT_FALSE(exchange.next(ended, 1h));  // not even what there is
    over.set_value();
  }};
  idle.request_stop();
  EXPECT_EQ(over.get_future().wait_for(5s), std::future_status::ready);
}
}  // namespace
