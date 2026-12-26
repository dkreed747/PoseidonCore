#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "poseidon/team.hpp"
#include "poseidon/value.hpp"

// clang-format off
// What Cores say to each other over a link: ADR 0019, "The frame". A contract between Cores, so any
// change of a byte is a new kVersion. Numbers are big-endian, and the bytes of each part are:
//
//   frame    version 1, sender 1, count 1, then the items
//   version  0xc0  the sender's number for the link, 0 to 3
//            0x3f  kVersion
//   item     kind 1, length 1 if it is not the last, carrier 1, age 1, id 5 to 8, part 4 if it is
//            one, content
//   kind     0x80  it is the last item. Its content ends with the frame
//            0x40  it is a part
//            0x30  0 a value, 1 a command, 2 a reply
//            0x0f  hops
//   length   of what follows it, up to the next item
//   id       the fields of ValueId, CommandId or ReplyId, in their order
//   part     number 2, of 2. The parts of n bytes hold ceil(n / of) each, and the last the rest
//   beacon   mission 1, holder 1, id 3, which of the robots 1 to 16 it hears 2 (robot 1 is 0x0001),
//            half a byte of cost for each of those in order, the first in the high half, then, if
//            mission has 0x80, two bits of link for each, the first in the highest, then, if
//            mission has 0x40, silence 1, then for each robot above 16: number 1, link and cost 1
//            (0x30 link, 0x0f cost)
//   mission  0x80  not all of the robots 1 to 16 were heard on their link 0
//            0x40  the last word of a robot that goes silent
//            0x3f  0 not said, 1 idle, 2 running, 3 recovering
//   silence  how long it lasts at most: code_silence
//   topics   for each: number 1, name hash 4, type hash 2, weight 1, max age 1: code_limit
//   weight   0x80  a tree of the source reads this key of other robots
//            0x7f  the weight itself
// clang-format on
namespace poseidon::team {

inline constexpr std::uint8_t kVersion = 5;
inline constexpr std::uint8_t kHops = 8;        // the most links an item crosses
inline constexpr std::size_t kLeastFrame = 32;  // the smallest a link may have, bytes
inline constexpr std::size_t kMostFrame = 65'536;
inline constexpr std::size_t kMostBeforeLast = 255;  // the length of an item that is not the last
inline constexpr std::uint8_t kMostLink = 3;

using Bytes = std::vector<std::byte>;

// Whose it is, for each kind. A robot is a number from 1 to 254. So is an operator, and 0 is one
// that is not listed.
struct ValueId {
  std::uint8_t source = 0;
  std::uint8_t run = 0;        // of the source's Core: goes up by one at each start, and turns over
  std::uint16_t sequence = 0;  // of the values it sent of this topic in the run. Turns over
  std::uint8_t topic = 0;
  bool operator==(const ValueId&) const = default;
};
struct CommandId {
  std::uint8_t oper = 0;  // who gave it
  std::uint8_t target = 0;
  std::uint32_t request = 0;
  std::uint8_t operation = 0;
  std::uint8_t of_use = 0;  // how long it is of use: code_limit
  bool operator==(const CommandId&) const = default;
};
struct ReplyId {
  std::uint8_t robot = 0;
  std::uint8_t oper = 0;
  std::uint32_t request = 0;
  std::uint8_t result = 0;
  bool operator==(const ReplyId&) const = default;
};

// Which piece of an item that was too large for one frame.
struct Part {
  std::uint16_t number = 0;  // from 0
  std::uint16_t of = 0;
  bool operator==(const Part&) const = default;
};

struct Item {
  std::variant<ValueId, CommandId, ReplyId> id;
  // How many links it may still cross, with the one it is sent on. A source gives it kHops, and
  // each robot that passes it on one less than it came with. One that came with 1 goes no further.
  std::uint8_t hops = kHops;
  std::uint8_t carrier = 0;  // the neighbour that passes it on. 0: nobody
  std::uint8_t age = 0;      // coded, when the frame was sent
  std::optional<Part> part;
  Bytes content;
  bool operator==(const Item&) const = default;
};

struct Frame {
  std::uint8_t sender = 0;
  std::uint8_t link = 0;
  std::uint8_t count = 0;   // one more with each frame of this link. The hearer measures loss by it
  std::vector<Item> items;  // may be none: that the sender is there is news too
  bool operator==(const Frame&) const = default;
};

// An age as its byte: up to a day, in steps of 4.6% of it, rounded to the nearest.
std::uint8_t code_age(double seconds);
double age_of(std::uint8_t code);
// How long a command is of use, coded as an age is, but for 0: without end, which is infinity here.
// So no limit becomes 0, however short, and one that is no number is the shortest.
std::uint8_t code_limit(double seconds);
double limit_of(std::uint8_t code);
std::uint8_t code_silence(double seconds);

// The bytes an item takes, as the last of a frame or before it.
std::size_t size(const Item& item, bool last);
// Throws std::invalid_argument for a number that is out of its range, or an item before the last
// that is longer than kMostBeforeLast.
Bytes encode(const Frame& frame);
// Nothing for bytes that are no frame of this version, or with a number out of its range. The end
// of the last item's content is that of the bytes, so a link must drop a frame that was cut.
std::optional<Frame> decode(std::span<const std::byte> bytes);
std::uint8_t claimed_version(std::span<const std::byte> bytes);

// The item in parts that each fit in `room` bytes as the last of a frame, or itself if it fits.
// Throws std::invalid_argument if no part fits, if more than 65535 are needed, and for a part that
// does not fit: a robot joins the parts before it passes the item on, and never cuts one again.
std::vector<Item> split(const Item& item, std::size_t room);

struct Ear {
  std::uint8_t cost = 0;
  std::uint8_t link = 0;
  auto operator<=>(const Ear&) const = default;
};
using Ears = std::map<std::uint8_t, Ear>;

// The value of topic 0, by which robots find each other.
struct Beacon {
  std::uint8_t mission = 0;  // its state
  std::uint8_t holder = 0;   // the operator who holds control
  std::uint32_t id = 0;      // a check of the robot's full ID: its low 24 bits
  Ears hears;
  std::optional<std::uint8_t> silence = std::nullopt;
  bool operator==(const Beacon&) const = default;
};
// Throws std::invalid_argument for a robot, a cost, a link, a mission or a silence out of its
// range.
Bytes encode(const Beacon& beacon);
// Nothing for bytes that are no beacon, or with a robot twice or a number out of its range.
std::optional<Beacon> decode_beacon(std::span<const std::byte> bytes);

std::uint32_t check_of(const Id& robot);
std::uint8_t code_mission(MissionState state);
std::optional<MissionState> mission_of(std::uint8_t code);

inline constexpr std::uint8_t kBeaconTopic = 0;
inline constexpr std::uint8_t kWhoTopic = 2;
inline constexpr std::uint8_t kTopicsTopic = 3;
inline constexpr std::uint8_t kFirstShared = 4;

struct Who {
  Id id;
  std::uint32_t authority = 0;
  std::string name;
  std::string role;
  bool operator==(const Who&) const = default;
};
Bytes encode(const Who& who);
std::optional<Who> decode_who(std::span<const std::byte> bytes);

struct Topic {
  std::uint8_t number = 0;
  std::uint32_t name_hash = 0;
  std::uint16_t type_hash = 0;
  bool is_read = false;
  std::uint8_t weight = 0;
  std::uint8_t max_age = 0;
  bool operator==(const Topic&) const = default;
};
Bytes encode(const std::vector<Topic>& topics);
std::optional<std::vector<Topic>> decode_topics(std::span<const std::byte> bytes);

// A copy of a value, for finding the newer of two.
struct Copy {
  double age = 0;             // now, seconds
  std::uint8_t hops = kHops;  // as its item came with
  std::uint8_t run = 0;
  std::uint16_t sequence = 0;
};
// Whether `one` was written after `other`, both of one source and topic. By age where that is
// clear. Else by sequence number within a run, and by run between two: ADR 0019, "Newest". The
// numbers fail with half a turn of the sequence between two copies in doubt: at ten values a second
// for copies of two hours, at one a second for copies of most of a day.
bool newer(const Copy& one, const Copy& other);

}  // namespace poseidon::team
