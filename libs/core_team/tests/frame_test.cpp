#include "poseidon/core/team/frame.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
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
    all.hears[robot] = {.cost = static_cast<std::uint8_t>(robot % 16)};
  }
  return all;
}

Beacon on_all_links(Beacon beacon) {
  for (auto& [robot, ear] : beacon.hears) {
    ear.link = robot % (kMostLink + 1);
  }
  return beacon;
}

// The bytes themselves: another Core, of another build, reads them.
TEST(Frame, IsTheseBytes) {
  Item part = value(bytes({0xee}));
  part.part = {.number = 1, .of = 0x0203};
  Item command = start();
  command.content = bytes({0xdd});
  Frame all = frame({part, command, reply()});
  all.link = 2;
  // clang-format off
  const Bytes sent = bytes({0x83, 2, 255,
                            0x43, 12, 5, 90, 2, 7, 1, 2, 4, 0, 1, 2, 3, 0xee,
                            0x18, 11, 0, 0, 1, 3, 0xa1, 0xb2, 0xc3, 0xd4, 9, 60, 0xdd,
                            0xa8, 0, 0, 3, 1, 0xa1, 0xb2, 0xc3, 0xd4, 1});
  // clang-format on
  EXPECT_EQ(encode(all), sent);
  EXPECT_EQ(decode(sent), all);
  Beacon heard{
      .mission = 2,
      .holder = 1,
      .id = 0xabcdef,
      .hears = {
          {1, {.cost = 4}}, {3, {.cost = 15}}, {16, {.cost = 2}}, {40, {.cost = 6, .link = 3}}}};
  const Bytes told = bytes({2, 1, 0xab, 0xcd, 0xef, 0x80, 0x05, 0x4f, 0x20, 40, 0x36});
  EXPECT_EQ(encode(heard), told);
  EXPECT_EQ(decode_beacon(told), heard);
  heard.hears[3].link = 1;
  heard.hears[16].link = 3;
  const Bytes with_links =
      bytes({0x82, 1, 0xab, 0xcd, 0xef, 0x80, 0x05, 0x4f, 0x20, 0x1c, 40, 0x36});
  EXPECT_EQ(encode(heard), with_links);
  EXPECT_EQ(decode_beacon(with_links), heard);
  heard.silence = 0x9a;
  const Bytes last_word =
      bytes({0xc2, 1, 0xab, 0xcd, 0xef, 0x80, 0x05, 0x4f, 0x20, 0x1c, 0x9a, 40, 0x36});
  EXPECT_EQ(encode(heard), last_word);
  EXPECT_EQ(decode_beacon(last_word), heard);
}

TEST(Frame, AContactAStartAReplyAndABeaconWith15NeighboursEachFitIn32Bytes) {
  EXPECT_EQ(encode(frame({value(Bytes(20))})).size(), 31);
  EXPECT_EQ(encode(frame({start()})).size(), 32);
  EXPECT_EQ(encode(frame({reply()})).size(), 13);
  EXPECT_EQ(encode(frame({value(encode(beacon(15)))})).size(), 26);
  Beacon longest = on_all_links(beacon(15));
  EXPECT_EQ(encode(frame({value(encode(longest))})).size(), 30);
  longest.silence = 1;
  EXPECT_EQ(encode(frame({value(encode(longest))})).size(), 31);
}

TEST(Frame, ComesBackAsItWasSent) {
  Item part = value(Bytes(kMostBeforeLast - 11));
  part.part = {.number = 6, .of = 7};
  const Frame sent = frame({part, start(), reply(), value(Bytes(1000))});
  EXPECT_EQ(decode(encode(sent)), sent);
  EXPECT_EQ(decode(encode(frame({}))), frame({}));
  for (const std::uint8_t neighbours : {0, 1, 2, 15, 30}) {
    for (Beacon told : {beacon(neighbours), on_all_links(beacon(neighbours))}) {
      EXPECT_EQ(decode_beacon(encode(told)), told);
      told.silence = 255;
      EXPECT_EQ(decode_beacon(encode(told)), told);
    }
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
  EXPECT_FALSE(decode(bytes({kVersion, 0, 9})));                             // from nobody
  EXPECT_FALSE(decode(bytes({kVersion, 2, 9, 0xb0, 0, 0, 1, 1, 1, 1, 1})));  // a kind there is not
}

// Neither sent nor taken: the item, and the byte of its frame that says so.
TEST(Frame, HasNoNumberOutOfItsRange) {
  EXPECT_THROW(encode(Frame{.sender = 0, .count = 1, .items = {}}), std::invalid_argument);
  EXPECT_THROW(encode(Frame{.sender = 255, .count = 1, .items = {}}), std::invalid_argument);
  EXPECT_THROW(encode(Frame{.sender = 1, .link = 4, .items = {}}), std::invalid_argument);
  EXPECT_FALSE(decode(bytes({kVersion, 0, 1})));
  EXPECT_FALSE(decode(bytes({kVersion, 255, 1})));
  const auto refused = [](Item item, auto change, std::size_t place, int number) {
    Bytes sent = encode(frame({item}));
    sent.at(place) = static_cast<std::byte>(number);
    EXPECT_FALSE(decode(sent)) << "byte " << place << " is " << number;
    change(item);
    EXPECT_THROW(encode(frame({item})), std::invalid_argument) << "byte " << place;
  };
  refused(value({}), [](Item& item) { item.hops = 0; }, 3, 0x80);
  refused(value({}), [](Item& item) { item.hops = kHops + 1; }, 3, 0x89);
  refused(value({}), [](Item& item) { item.carrier = 255; }, 4, 255);
  refused(value({}), [](Item& item) { item.id = ValueId{.source = 0}; }, 6, 0);
  refused(value({}), [](Item& item) { item.id = ValueId{.source = 255}; }, 6, 255);
  refused(start(), [](Item& item) { item.id = CommandId{.oper = 255, .target = 3}; }, 6, 255);
  refused(start(), [](Item& item) { item.id = CommandId{.oper = 1, .target = 0}; }, 7, 0);
  refused(reply(), [](Item& item) { item.id = ReplyId{.robot = 0, .oper = 1}; }, 6, 0);
  refused(reply(), [](Item& item) { item.id = ReplyId{.robot = 3, .oper = 255}; }, 7, 255);
  Item part = value({});
  part.part = {.number = 1, .of = 2};
  refused(part, [](Item& item) { item.part = {.number = 2, .of = 2}; }, 12, 2);

  for (const auto& [robot, ear] : {std::pair{0, Ear{}},
                                   {255, {}},
                                   {2, {.cost = 16}},
                                   {40, {.cost = 16}},
                                   {2, {.link = 4}},
                                   {40, {.link = 4}}}) {
    EXPECT_THROW(encode(Beacon{.hears = {{robot, ear}}}), std::invalid_argument) << robot;
  }
  EXPECT_THROW(encode(Beacon{.mission = 64, .hears = {}}), std::invalid_argument);
  EXPECT_THROW(encode(Beacon{.hears = {}, .silence = 0}), std::invalid_argument);
  EXPECT_FALSE(decode_beacon(bytes({0x40, 0, 0, 0, 0, 0, 0})));
  EXPECT_FALSE(decode_beacon(bytes({0x40, 0, 0, 0, 0, 0, 0, 0})));
  const Bytes none = encode(Beacon{});
  for (const auto& more : {bytes({0, 1}), bytes({255, 1}), bytes({3, 1}), bytes({40, 0x40}),
                           bytes({40, 1, 40, 2}), bytes({40})}) {
    Bytes told = none;
    told.insert(told.end(), more.begin(), more.end());
    EXPECT_FALSE(decode_beacon(told));
  }
  for (const Bytes& whole : {encode(beacon(15)), encode(on_all_links(beacon(15)))}) {
    for (std::size_t length = 0; length < whole.size(); ++length) {
      EXPECT_FALSE(decode_beacon(std::span{whole}.first(length))) << length;
    }
  }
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
  EXPECT_EQ(split(parts[0], room), std::vector{parts[0]});  // a part that fits is itself
  EXPECT_THROW(split(parts[0], room - 1), std::invalid_argument);
  large.content.resize(65'535);
  EXPECT_EQ(split(large, 13).size(), 65'535);  // a byte in each
  large.content.resize(65'536);
  EXPECT_THROW(split(large, 13), std::invalid_argument);
}

// A value may change to another link between two of its parts.
TEST(Frame, PartsCutForTwoLinksAreTheSameIfThereAreAsMany) {
  const Item large = value(Bytes(100));
  EXPECT_EQ(split(large, 72), split(large, 62));
  EXPECT_EQ(split(large, 72).front().content.size(), 50);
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

TEST(Limit, IsWithoutEndOnlyWhenItIsToldSo) {
  const double endless = std::numeric_limits<double>::infinity();
  EXPECT_EQ(code_limit(endless), 0);
  EXPECT_EQ(limit_of(0), endless);
  for (const double short_one : {0.01, 0.0, -5.0, -endless, std::nan("")}) {
    EXPECT_EQ(code_limit(short_one), 1) << short_one;
  }
  EXPECT_NEAR(limit_of(code_limit(60)), 60, 1.4);
}

TEST(Silence, IsNeverToldShorterThanItIsUpToADay) {
  for (const double seconds : {0.01, 0.1, 1.0, 59.0, 61.0, 600.0, 3600.0, 86'000.0, 86'400.0}) {
    const double told = limit_of(code_silence(seconds));
    EXPECT_GE(told, seconds - 1e-6);
    EXPECT_LE(told, (seconds * 1.05) + 0.05);
  }
  EXPECT_EQ(code_silence(1e9), 255);
  EXPECT_EQ(code_silence(-1), 1);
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
    return Copy{.age = age,
                .hops = static_cast<std::uint8_t>(kHops + 1 - hops),
                .run = written_as.run,
                .sequence = written_as.sequence};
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

// The doubt itself: 2.3% of an age for each link, and half a second, of both copies together.
TEST(Newest, GoesByTheNumbersUpToTheDoubtOfBothAgesAndByAgeBeyond) {
  const Copy direct{.age = 1000, .hops = kHops, .run = 1, .sequence = 1};
  Copy far{.age = 1200, .hops = 1, .run = 1, .sequence = 2};  // eight links: 235 s, and 23 s
  EXPECT_TRUE(newer(far, direct));
  far.age = 1300;
  EXPECT_FALSE(newer(far, direct));
  const Copy near{.age = 1040, .hops = kHops, .run = 1, .sequence = 2};  // one link: 24 s, and 23 s
  EXPECT_TRUE(newer(near, direct));
  const Copy fresh{.age = 0, .hops = kHops, .run = 1, .sequence = 1};
  Copy aged{.age = 1.0, .hops = kHops, .run = 1, .sequence = 2};
  EXPECT_TRUE(newer(aged, fresh));
  aged.age = 1.2;
  EXPECT_FALSE(newer(aged, fresh));
}

// Two copies cross eight links each. All ages of the later one are rounded up, all of the earlier
// one down, so it looks younger by far.
TEST(Newest, IsRightWhenEveryRoundingGoesTheWrongWay) {
  const auto crossed = [](double past_the_step) {
    double age = 0;
    double truly = 0;
    for (int code = 150; code < 150 + (3 * kHops); code += 3) {
      const double sent = std::expm1((code + past_the_step) * std::log1p(86'400) / 255);
      truly += sent - age;
      age = age_of(code_age(sent));
    }
    return std::pair{age, truly};
  };
  const auto [high, late] = crossed(0.501);
  const auto [low, early] = crossed(0.499);
  const double wait = late + 1 - early;  // so that it was written one second before
  EXPECT_GT(high, low + wait + 100);
  const Copy later{.age = high, .hops = 1, .run = 1, .sequence = 2};
  const Copy earlier{.age = low + wait, .hops = 1, .run = 1, .sequence = 1};
  EXPECT_TRUE(newer(later, earlier));
  EXPECT_FALSE(newer(earlier, later));
}

// An age stops at a day. One of five days, just handed on, then looks younger than one of 1.2 days
// that waited here.
TEST(Newest, GoesByTheNumbersWhenBothAreOlderThanAnAgeCanSay) {
  const Copy old{.age = age_of(code_age(5 * 86'400)), .hops = 7, .run = 1, .sequence = 100};
  Copy later{.age = 1.2 * 86'400, .hops = kHops, .run = 1, .sequence = 900};
  EXPECT_TRUE(newer(later, old));
  EXPECT_FALSE(newer(old, later));
  later.run = 2;
  later.sequence = 1;
  EXPECT_TRUE(newer(later, old));
  EXPECT_FALSE(newer(old, later));
}

// A day and more of values, one a second, is past half a turn of the numbers: the age tells.
TEST(Newest, GoesByAgeWhenOnlyOneIsOlderThanAnAgeCanSay) {
  const Copy old{.age = 2 * 86'400, .hops = kHops, .run = 1, .sequence = 100};
  const Copy later{.age = 3600, .hops = kHops, .run = 1, .sequence = 40'000};
  EXPECT_TRUE(newer(later, old));
  EXPECT_FALSE(newer(old, later));
}

TEST(Newest, ACopySeenAlreadyIsNotNewer) {
  const Copy seen{.age = 10, .hops = kHops, .run = 1, .sequence = 5};
  EXPECT_FALSE(newer(seen, seen));
}

TEST(Who, NamesAndRolesComeBackAndTheBytesAreAsTheContractSays) {
  const Who who{.id = {.bytes = {1, 2}}, .authority = 0x01020304, .name = "auv1", .role = "scout"};
  const Bytes bytes = encode(who);
  EXPECT_EQ(bytes.size(), 16 + 4 + 1 + 4 + 5);
  EXPECT_EQ(bytes.at(19), std::byte{4});
  EXPECT_EQ(bytes.at(20), std::byte{4});
  EXPECT_EQ(decode_who(bytes), who);
  EXPECT_EQ(decode_who(std::span{bytes}.first(24)), std::nullopt);
}

TEST(Who, ANameThatIsNoLineIsRefusedBothWays) {
  for (const std::string& name : {std::string{}, std::string(65, 'a'), std::string{"a\nb"}}) {
    EXPECT_THROW(encode(Who{.id = {}, .authority = 0, .name = name, .role = ""}),
                 std::invalid_argument);
  }
  EXPECT_THROW(encode(Who{.id = {}, .authority = 0, .name = "a", .role = "a\nb"}),
               std::invalid_argument);
  Bytes bytes = encode(Who{.id = {}, .authority = 0, .name = "a", .role = "scout"});
  bytes.back() = std::byte{'\n'};
  EXPECT_EQ(decode_who(bytes), std::nullopt);
}

TEST(Topics, ComeBackInNineBytesEach) {
  const std::vector<Topic> topics{
      {.number = 4, .name_hash = 0x01020304, .type_hash = 5, .weight = 1, .max_age = 7},
      {.number = 255, .name_hash = 8, .type_hash = 9, .weight = 0, .max_age = 0}};
  const Bytes bytes = encode(topics);
  EXPECT_EQ(bytes.size(), 18);
  EXPECT_EQ(decode_topics(bytes), topics);
  EXPECT_EQ(decode_topics(std::span{bytes}.first(17)), std::nullopt);
  EXPECT_EQ(decode_topics({}), std::vector<Topic>{});
}

TEST(Topics, ANumberOfTheCoresOwnOrOneThatIsThereTwiceIsRefused) {
  EXPECT_EQ(decode_topics(encode({Topic{.number = 3}})), std::nullopt);
  EXPECT_EQ(decode_topics(encode({Topic{.number = 4}, Topic{.number = 4}})), std::nullopt);
}

TEST(Beacon, HasTheLastThreeBytesOfTheFullId) {
  EXPECT_EQ(check_of({.bytes = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 1, 2, 3}}), 0x010203);
}
}  // namespace
