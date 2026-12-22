#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <variant>
#include <vector>

// What Cores say to each other over a link: ADR 0019, "The frame". A contract between Cores, so any
// change of a byte is a new kVersion. Numbers are big-endian.
//
//   frame    version 1, sender 1, count 1, then the items, as many as fit
//   item     kind 1, [length 1], carrier 1, age 1, whose it is, [how long of use 1], [part 4],
//   content kind     0x80 the last item, which has no length   0x40 a part   0x30 which kind   0x0f
//   hops left length   of what follows it, up to the next item
namespace poseidon::team {

inline constexpr std::uint8_t kVersion = 1;
inline constexpr std::uint8_t kHops = 8;             // what a source gives an item. 15 is the most
inline constexpr std::size_t kLeastFrame = 32;       // the smallest a link may have, bytes
inline constexpr std::size_t kMostBeforeLast = 255;  // the length of an item that is not the last

using Bytes = std::vector<std::byte>;

// Whose it is, for each kind. Robots and operators are numbers from 1 to 254, and 0 is nobody.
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
  std::uint8_t of_use = 0;  // how long, coded as an age is. 0: without end, a stop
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
  std::uint8_t hops = kHops;  // left
  std::uint8_t carrier = 0;   // the neighbour that passes it on. 0: nobody
  std::uint8_t age = 0;       // coded, when the frame was sent
  std::optional<Part> part;
  Bytes content;
  bool operator==(const Item&) const = default;
};

struct Frame {
  std::uint8_t sender = 0;
  std::uint8_t count = 0;   // one more with each frame of this link. The hearer measures loss by it
  std::vector<Item> items;  // may be none: that the sender is there is news too
  bool operator==(const Frame&) const = default;
};

// An age as its byte: up to a day, in steps of 4.6% of it, rounded to the nearest.
std::uint8_t code_age(double seconds);
double age_of(std::uint8_t code);

// The bytes an item takes, as the last of a frame or before it.
std::size_t size(const Item& item, bool last);
// Throws std::invalid_argument for an item before the last that is longer than kMostBeforeLast.
Bytes encode(const Frame& frame);
// Nothing for bytes that are no whole frame of this version.
std::optional<Frame> decode(std::span<const std::byte> bytes);

// The item in parts that each fit in `room` bytes as the last of a frame, or itself if it fits.
// Throws std::invalid_argument if no part fits, or more than 65535 are needed.
std::vector<Item> split(const Item& item, std::size_t room);

// The value of topic 0, by which robots find each other.
struct Beacon {
  std::uint8_t mission = 0;  // its state
  std::uint8_t holder = 0;   // the operator who holds control
  std::uint32_t id = 0;      // a check of the robot's full ID: its low 24 bits
  // Who it hears, and what the link to each costs, a step from 0 to 15.
  std::map<std::uint8_t, std::uint8_t> hears;
  bool operator==(const Beacon&) const = default;
};
Bytes encode(const Beacon& beacon);
std::optional<Beacon> decode_beacon(std::span<const std::byte> bytes);

// A copy of a value, for finding the newer of two.
struct Copy {
  double age = 0;  // now, seconds
  int hops = 1;    // the links it crossed. Each one rounded its age
  std::uint8_t run = 0;
  std::uint16_t sequence = 0;
};
// Whether `one` was written after `other`, both of one source and topic. By age where that is
// clear. Else by sequence number within a run, and by run between two: ADR 0019 row 16. It cannot
// tell two of about a day or more with half a turn of the sequence between them.
bool newer(const Copy& one, const Copy& other);

}  // namespace poseidon::team
