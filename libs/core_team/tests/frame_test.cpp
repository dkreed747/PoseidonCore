#include "poseidon/core/team/frame.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace poseidon::team;

Bytes bytes(std::initializer_list<int> numbers) {
  Bytes all;
  for (const int number : numbers) {
    all.push_back(static_cast<std::byte>(number));
  }
  return all;
}
Item value(Bytes content) {
  return {.id = ValueId{.source = 2, .run = 7, .sequence = 0x0102, .topic = 4},
          .hops = 3,
          .carrier = 5,
          .age = 90,
          .part = {},
          .content = std::move(content)};
}
Item start() {
  return {
      .id = CommandId{.oper = 1, .target = 3, .request = 0xa1b2c3d4, .operation = 9, .of_use = 60},
      .part = {},
      .content = Bytes(18)};  // the mission's hash 8, arguments 10
}
Item reply() {
  return {.id = ReplyId{.robot = 3, .oper = 1, .request = 0xa1b2c3d4, .result = 1},
          .part = {},
          .content = {}};
}
Frame frame(std::vector<Item> items) {
  return {.sender = 2, .count = 255, .items = std::move(items)};
}
Beacon beacon(std::uint8_t neighbours) {
  Beacon all{.mission = 2, .holder = 1, .id = 0xabcdef, .hears = {}};
  for (std::uint8_t robot = 2; robot < 2 + neighbours; ++robot) {
    all.hears[robot] = robot % 16;
  }
  return all;
}

// The bytes themselves: another Core, of another build, reads them.
TEST(Frame, IsTheseBytes) {
  EXPECT_EQ(encode(frame({value(bytes({0xee})), reply()})), bytes({1,
                                                                   2,
                                                                   255,  //
                                                                   0x03,
                                                                   8,
                                                                   5,
                                                                   90,
                                                                   2,
                                                                   7,
                                                                   1,
                                                                   2,
                                                                   4,
                                                                   0xee,  //
                                                                   0x80 | 0x20 | kHops,
                                                                   0,
                                                                   0,
                                                                   3,
                                                                   1,
                                                                   0xa1,
                                                                   0xb2,
                                                                   0xc3,
                                                                   0xd4,
                                                                   1}));
  EXPECT_EQ(
      encode(Beacon{
          .mission = 2, .holder = 1, .id = 0xabcdef, .hears = {{1, 4}, {3, 15}, {16, 2}, {40, 6}}}),
      bytes({2, 1, 0xab, 0xcd, 0xef, 0x80, 0x05, 0x4f, 0x20, 40, 6}));
}

TEST(Frame, AContactAStartAReplyAndABeaconWith15NeighboursEachFitIn32Bytes) {
  EXPECT_EQ(encode(frame({value(Bytes(20))})).size(), 31);
  EXPECT_EQ(encode(frame({start()})).size(), 32);
  EXPECT_EQ(encode(frame({reply()})).size(), 13);
  EXPECT_EQ(encode(frame({value(encode(beacon(15)))})).size(), 26);
}

TEST(Frame, ComesBackAsItWasSent) {
  Item part = value(Bytes(kMostBeforeLast - 11));
  part.part = {.number = 6, .of = 7};
  const Frame sent = frame({part, start(), reply(), value(Bytes(1000))});
  EXPECT_EQ(decode(encode(sent)), sent);
  EXPECT_EQ(decode(encode(frame({}))), frame({}));
  for (const std::uint8_t neighbours : {0, 1, 2, 15, 30}) {
    EXPECT_EQ(decode_beacon(encode(beacon(neighbours))), beacon(neighbours));
  }
}

TEST(Frame, TakesAsManyBytesAsItsItemsSay) {
  const std::vector<Item> items{value(Bytes(7)), start(), reply()};
  EXPECT_EQ(encode(frame(items)).size(),
            3 + size(items[0], false) + size(items[1], false) + size(items[2], true));
  EXPECT_THROW(encode(frame({value(Bytes(kMostBeforeLast)), reply()})), std::invalid_argument);
}

TEST(Frame, IsNothingWhenItIsCutOrOfAnotherVersion) {
  const Bytes whole = encode(frame({start(), reply()}));
  for (std::size_t length = 0; length < whole.size(); ++length) {
    if (length != 3) {  // the header alone is a frame
      EXPECT_FALSE(decode(std::span{whole}.first(length))) << length;
    }
  }
  Bytes other = whole;
  other[0] = std::byte{kVersion + 1};
  EXPECT_FALSE(decode(other));
  EXPECT_FALSE(decode(bytes({1, 0, 9})));                             // from nobody
  EXPECT_FALSE(decode(bytes({1, 2, 9, 0xb0, 0, 0, 1, 1, 1, 1, 1})));  // a kind there is not
}

TEST(Frame, OfAnyBytesIsReadWithoutHarm) {
  std::mt19937 random{1};  // NOLINT(cert-msc32-c,cert-msc51-cpp): the same bytes each time
  for (int round = 0; round < 100'000; ++round) {
    Bytes noise(random() % 64);
    std::ranges::generate(noise, [&random] { return static_cast<std::byte>(random()); });
    if (noise.size() > 1) {
      noise[0] = std::byte{kVersion};
    }
    if (const auto read = decode(noise)) {
      EXPECT_EQ(encode(*read), noise);
    }
    static_cast<void>(decode_beacon(noise));
  }
}

TEST(Frame, SplitsAnItemThatIsTooLarge) {
  Item large = value({});
  for (int each = 0; each < 100; ++each) {
    large.content.push_back(static_cast<std::byte>(each));
  }
  const std::size_t room = kLeastFrame - 3;
  Bytes joined;
  const std::vector<Item> parts = split(large, room);
  ASSERT_EQ(parts.size(), 6);  // 29 bytes, of which 12 are its headers
  std::uint16_t number = 0;
  for (const Item& part : parts) {
    EXPECT_LE(encode(frame({part})).size(), kLeastFrame);
    EXPECT_EQ(part.id, large.id);
    EXPECT_EQ(part.part, (Part{.number = number++, .of = 6}));
    joined.insert(joined.end(), part.content.begin(), part.content.end());
  }
  EXPECT_EQ(joined, large.content);
  EXPECT_EQ(split(large, 200), std::vector{large});
  EXPECT_THROW(split(large, 12), std::invalid_argument);
}

TEST(Age, IsGoodToHalfAStep) {
  EXPECT_EQ(code_age(0), 0);
  EXPECT_EQ(code_age(86'400), 255);
  EXPECT_EQ(code_age(1e9), 255);
  EXPECT_NEAR(age_of(code_age(60)), 60, 1.4);
  for (int code = 0; code < 256; ++code) {
    EXPECT_EQ(code_age(age_of(static_cast<std::uint8_t>(code))), code);
  }
}

// ADR 0019 row 16, measured: the numbers are in the ADR. A source writes a topic at most once a
// second and starts again now and then. Two of its values, a day old at most, cross up to eight
// links each, wait at every robot and meet at one. Which was written later is known here.
TEST(Newest, IsRightWhateverTheAgesTheRestartsAndTheNumbersThatTurnOver) {
  std::mt19937 random{1};  // NOLINT(cert-msc32-c,cert-msc51-cpp): the same case each time
  const auto between = [&random](double least, double most) {
    return std::uniform_real_distribution{least, most}(random);
  };
  // A copy of a value written `written` seconds ago.
  const auto arrived = [&](double written, const ValueId& written_as) {
    const int hops = 1 + static_cast<int>(random() % kHops);
    const double wait = written / (hops + 1);
    double age = wait;
    for (int hop = 0; hop < hops; ++hop) {  // a link may take a little less or more than it says
      age = std::max(age_of(code_age(age)) + between(-0.05, 0.05), 0.0) + wait;
    }
    return Copy{.age = age, .hops = hops, .run = written_as.run, .sequence = written_as.sequence};
  };
  int wrong = 0;
  int wrong_by_age = 0;
  int wrong_by_number = 0;
  constexpr int kPairs = 200'000;
  for (int pair = 0; pair < kPairs; ++pair) {
    const double oldest = std::exp(between(1, std::log(86'400)));
    const double period = between(1, std::min(oldest, 60.0));
    const auto apart = static_cast<int>(std::exp(between(0, std::log(oldest / period))));
    const auto run = static_cast<std::uint8_t>(random());
    const auto sequence = static_cast<std::uint16_t>(random());
    ValueId before{.run = run, .sequence = static_cast<std::uint16_t>(sequence - apart)};
    if (pair % 4 == 0) {  // the source has started again in between
      before = {.run = static_cast<std::uint8_t>(run - 1 - (random() % 5)),
                .sequence = static_cast<std::uint16_t>(random())};
    }
    const Copy late = arrived(oldest - (apart * period), {.run = run, .sequence = sequence});
    const Copy early = arrived(oldest, before);
    wrong += static_cast<int>(!newer(late, early) || newer(early, late));
    wrong_by_age += static_cast<int>(late.age >= early.age);
    wrong_by_number +=
        static_cast<int>(static_cast<std::int16_t>(late.sequence - early.sequence) <= 0);
  }
  RecordProperty("wrong_by_age", wrong_by_age);
  RecordProperty("wrong_by_number", wrong_by_number);
  EXPECT_EQ(wrong, 0) << "of " << kPairs;
  EXPECT_GT(wrong_by_age, kPairs / 100);  // so neither would do alone
  EXPECT_GT(wrong_by_number, kPairs / 100);
}

TEST(Newest, ACopySeenAlreadyIsNotNewer) {
  const Copy seen{.age = 10, .hops = 1, .run = 1, .sequence = 5};
  EXPECT_FALSE(newer(seen, seen));
}
}  // namespace
