#include "poseidon/core/team/parts.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace {
using namespace poseidon::team;

constexpr std::size_t kSound = kLeastFrame - 3;

Item value(std::size_t bytes, std::uint16_t sequence = 0, std::uint8_t topic = kFirstShared) {
  return {.id = ValueId{.source = 1, .run = 2, .sequence = sequence, .topic = topic},
          .part = {},
          .content = Bytes(bytes, static_cast<std::byte>(sequence))};
}

Item next(PartsToSend& parts, const Item& item, double now = 0, std::size_t room = kSound) {
  return parts.next({.item = item}, now, room).value_or(Item{});
}

TEST(PartsToSend, FinishesAValueBeforeItStartsTheNextOne) {
  PartsToSend parts;
  const Item first = value(40, 1);
  const std::vector<Item> cut = split(first, kSound);
  ASSERT_EQ(cut.size(), 3);
  for (std::uint16_t number = 0; number < 3; ++number) {
    const Item newest = value(40, 1 + number);
    const Item part = next(parts, newest);
    EXPECT_EQ(part, cut.at(number));
    EXPECT_EQ(next(parts, newest), part);
    EXPECT_EQ(parts.sent(part), number == 2 ? std::optional{first} : std::nullopt);
  }
  EXPECT_EQ(next(parts, value(40, 4), 0), split(value(40, 4), kSound).front());
}

TEST(PartsToSend, AValueThatHasSentNothingYetGivesWayToANewerOne) {
  PartsToSend parts;
  next(parts, value(40, 1), 0);
  EXPECT_EQ(next(parts, value(40, 2), 1), split(value(40, 2), kSound).front());
}

TEST(PartsToSend, AShortValueThatIsSentEndsALongOneBeforeIt) {
  PartsToSend parts;
  parts.sent(next(parts, value(40, 1)));
  EXPECT_EQ(parts.sent(value(5, 2)), value(5, 2));
  EXPECT_EQ(next(parts, value(40, 3), 0), split(value(40, 3), kSound).front());
}

TEST(PartsToSend, APartIsAsOldAsItsValueWhenItIsSent) {
  PartsToSend parts;
  Item item = value(40);
  item.age = code_age(10);
  parts.sent(next(parts, item, 100));
  EXPECT_EQ(next(parts, item, 160).age, code_age(age_of(code_age(10)) + 60));
}

TEST(PartsToSend, GivesUpAValuePastItsMaxAgeAndSaysWhenThatKeepsHappening) {
  PartsToSend parts;
  double now = 0;
  for (std::uint16_t each = 1; each <= 4; ++each) {
    const Item item = value(40, each);
    const auto part = parts.next({.item = item, .max_age_s = 60}, now, kSound);
    EXPECT_EQ(part, split(item, kSound).front());
    EXPECT_EQ(parts.are_too_slow_for(item), each == 4);
    parts.sent(part.value_or(Item{}));
    now += 61;
  }
  parts.sent(value(5));
  EXPECT_FALSE(parts.are_too_slow_for(value(5)));
}

TEST(PartsToSend, StartsAgainWhenAPartNoLongerFits) {
  PartsToSend parts;
  const Item item = value(100);
  parts.sent(next(parts, item, 0, 60));
  EXPECT_EQ(next(parts, item), split(item, kSound).front());
}

TEST(PartsToSend, FinishesAlsoOverALinkWhoseFramesKeepChanging) {
  PartsToSend parts;
  PartsHeard heard;
  const Item item = value(100);
  std::optional<Item> whole;
  for (int turn = 0; turn < 8 && !whole; ++turn) {
    const Item part = next(parts, item, 0, turn % 2 == 0 ? kSound + 8 : kSound);
    parts.sent(part);
    whole = heard.join(0, part, 0);
  }
  EXPECT_EQ(whole, item);
}

TEST(PartsHeard, JoinsPartsInAnyOrderAndOneThatComesTwice) {
  PartsHeard heard;
  const Item item = value(40);
  const auto parts = split(item, kSound);
  for (const std::size_t number : {2, 0, 2}) {
    EXPECT_EQ(heard.join(0, parts.at(number), 0), std::nullopt);
  }
  EXPECT_EQ(heard.join(0, parts.at(1), 0), item);
  EXPECT_EQ(heard.bytes(), 0);
}

TEST(PartsHeard, NeverMixesTwoValuesNorTwoWaysToCutOne) {
  PartsHeard heard;
  const Item item = value(40, 2);
  heard.join(0, split(value(40, 1), kSound).at(0), 0);
  heard.join(0, split(item, 40).at(0), 0);
  const auto parts = split(item, kSound);
  EXPECT_EQ(heard.join(0, parts.at(1), 0), std::nullopt);
  EXPECT_EQ(heard.join(0, parts.at(2), 0), std::nullopt);
  EXPECT_EQ(heard.join(0, parts.at(0), 0), item);
}

TEST(PartsHeard, ALatePartOfAnOlderValueLeavesTheNewerOneAlone) {
  PartsHeard heard;
  const Item item = value(40, 2);
  const auto parts = split(item, kSound);
  heard.join(0, parts.at(0), 0);
  heard.join(0, parts.at(1), 0);
  EXPECT_EQ(heard.join(0, split(value(40, 1), kSound).at(2), 0), std::nullopt);
  EXPECT_EQ(heard.join(0, parts.at(2), 0), item);
}

TEST(PartsHeard, ANumberThatBeganAgainIsNewerOnceTheOldPartsAreOlder) {
  PartsHeard heard;
  heard.join(0, split(value(30, 500), kSound).at(0), 0);
  const Item item = value(30, 1);
  const auto parts = split(item, kSound);
  heard.join(0, parts.at(0), 60);
  EXPECT_EQ(heard.join(0, parts.at(1), 60), item);
}

TEST(PartsHeard, TwoLinksWithOtherFramesDoNotDisturbEachOther) {
  PartsHeard heard;
  const Item item = value(40);
  const auto small = split(item, kSound);
  const auto large = split(item, 40);
  ASSERT_NE(small.size(), large.size());
  heard.join(0, small.at(0), 0);
  heard.join(1, large.at(0), 0);
  heard.join(0, small.at(1), 0);
  EXPECT_EQ(heard.join(1, large.at(1), 0), item);
  EXPECT_EQ(heard.join(0, small.at(2), 0), item);
}

TEST(PartsHeard, ForgetsPartsWhoseRestNeverComes) {
  PartsHeard heard;
  const auto parts = split(value(30), kSound);
  heard.join(0, parts.at(0), 0);
  heard.join(0, split(value(30, 0, kFirstShared + 1), kSound).at(0), PartsHeard::kKeptFor + 1);
  EXPECT_EQ(heard.join(0, parts.at(1), PartsHeard::kKeptFor + 1), std::nullopt);
}

TEST(PartsHeard, KeepsNoMoreThanItsShareOfMemoryWhateverIsClaimed) {
  PartsHeard heard;
  Item part = value(0);
  part.part = {.number = 0, .of = kMostParts + 1};
  heard.join(0, part, 0);
  EXPECT_EQ(heard.bytes(), 0);
  for (std::uint16_t each = 0; each < 20'000; ++each) {
    const auto topic = static_cast<std::uint8_t>(each / kMostParts);
    part = value(each % 2 == 0 ? 0 : 5000, 0, topic);
    part.part = {.number = static_cast<std::uint16_t>(each % (kMostParts - 1)), .of = kMostParts};
    heard.join(static_cast<std::uint8_t>(each % 4), part, each);
    ASSERT_LE(heard.bytes(), PartsHeard::kMostBytes);
  }
  const Item largest = value(kMostContent);
  std::optional<Item> whole;
  for (const Item& each : split(largest, 300)) {
    whole = heard.join(0, each, 20'000);
  }
  EXPECT_EQ(whole, largest);
  for (std::uint16_t number = 0; number < 100; ++number) {
    part = value(1000);
    part.part = {.number = number, .of = 100};
    EXPECT_EQ(heard.join(0, part, 20'000), std::nullopt);
  }
}

}  // namespace
