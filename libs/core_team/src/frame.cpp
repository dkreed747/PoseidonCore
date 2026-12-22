#include "poseidon/core/team/frame.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace poseidon::team {
namespace {
constexpr unsigned kLast = 0x80;
constexpr unsigned kPart = 0x40;
constexpr unsigned kKindShift = 4;
constexpr unsigned kKind = 0x3;
constexpr unsigned kHopsMask = 0x0f;
constexpr double kDay = 86400;

class Writer {
 public:
  template <std::unsigned_integral... T>
  void put(T... numbers) {
    (one(numbers), ...);
  }
  void put(const Bytes& more) { bytes_.insert(bytes_.end(), more.begin(), more.end()); }
  [[nodiscard]] Bytes take() { return std::move(bytes_); }

 private:
  template <std::unsigned_integral T>
  void one(T number) {
    for (std::size_t left = sizeof(T); left-- > 0;) {
      bytes_.push_back(static_cast<std::byte>(number >> (8 * left)));
    }
  }
  Bytes bytes_;
};

// Reads numbers off the front. Past the end it gives zeros and is no longer good.
class Reader {
 public:
  explicit Reader(std::span<const std::byte> bytes) : bytes_{bytes} {}
  template <std::unsigned_integral... T>
  void get(T&... numbers) {
    (one(numbers), ...);
  }
  std::span<const std::byte> take(std::size_t count) {
    good_ = good_ && count <= bytes_.size();
    const auto front = bytes_.first(good_ ? count : 0);
    bytes_ = bytes_.subspan(front.size());
    return front;
  }
  [[nodiscard]] std::size_t left() const { return bytes_.size(); }
  [[nodiscard]] bool good() const { return good_; }

 private:
  template <std::unsigned_integral T>
  void one(T& number) {
    std::uint64_t all = 0;
    for (const std::byte each : take(sizeof(T))) {
      all = (all << 8U) | std::to_integer<std::uint64_t>(each);
    }
    number = static_cast<T>(all);
  }
  std::span<const std::byte> bytes_;
  bool good_ = true;
};

// The fields of each kind, in the order they are sent, for reading and for writing.
void fields(auto&& does, auto& whose) {
  if constexpr (requires { whose.topic; }) {
    does(whose.source, whose.run, whose.sequence, whose.topic);
  } else if constexpr (requires { whose.target; }) {
    does(whose.oper, whose.target, whose.request, whose.operation, whose.of_use);
  } else {
    does(whose.robot, whose.oper, whose.request, whose.result);
  }
}

// What follows an item's kind and length.
Bytes body(const Item& item) {
  Writer out;
  const auto put = [&out](auto... numbers) { out.put(numbers...); };
  put(item.carrier, item.age);
  std::visit([&put](const auto& whose) { fields(put, whose); }, item.id);
  if (item.part) {
    put(item.part->number, item.part->of);
  }
  out.put(item.content);
  return out.take();
}

std::optional<Item> decode_item(unsigned kind, std::span<const std::byte> bytes) {
  Reader from{bytes};
  const auto get = [&from](auto&... numbers) { from.get(numbers...); };
  Item item;
  item.hops = static_cast<std::uint8_t>(kind & kHopsMask);
  get(item.carrier, item.age);
  switch ((kind >> kKindShift) & kKind) {
    case 0:
      item.id = ValueId{};
      break;
    case 1:
      item.id = CommandId{};
      break;
    case 2:
      item.id = ReplyId{};
      break;
    default:
      return std::nullopt;
  }
  std::visit([&get](auto& whose) { fields(get, whose); }, item.id);
  if ((kind & kPart) != 0) {
    Part& part = item.part.emplace();
    get(part.number, part.of);
    if (part.number >= part.of) {
      return std::nullopt;
    }
  }
  const auto content = from.take(from.left());
  item.content.assign(content.begin(), content.end());
  return from.good() ? std::optional{std::move(item)} : std::nullopt;
}
}  // namespace

std::uint8_t code_age(double seconds) {
  return static_cast<std::uint8_t>(
      std::lround(255 * std::log1p(std::clamp(seconds, 0.0, kDay)) / std::log1p(kDay)));
}
double age_of(std::uint8_t code) { return std::expm1(code * std::log1p(kDay) / 255); }

std::size_t size(const Item& item, bool last) { return body(item).size() + (last ? 1 : 2); }

Bytes encode(const Frame& frame) {
  Writer out;
  out.put(kVersion, frame.sender, frame.count);
  for (const Item& item : frame.items) {
    const bool last = &item == &frame.items.back();
    const Bytes rest = body(item);
    out.put(static_cast<std::uint8_t>((last ? kLast : 0) | (item.part ? kPart : 0) |
                                      (item.id.index() << kKindShift) | (item.hops & kHopsMask)));
    if (!last) {
      if (rest.size() > kMostBeforeLast) {
        throw std::invalid_argument("a long item goes last in its frame, or in parts");
      }
      out.put(static_cast<std::uint8_t>(rest.size()));
    }
    out.put(rest);
  }
  return out.take();
}

std::optional<Frame> decode(std::span<const std::byte> bytes) {
  Reader from{bytes};
  std::uint8_t version = 0;
  Frame frame;
  from.get(version, frame.sender, frame.count);
  if (!from.good() || version != kVersion || frame.sender == 0) {
    return std::nullopt;
  }
  bool last = from.left() == 0;
  while (!last) {
    std::uint8_t kind = 0;
    from.get(kind);
    last = (kind & kLast) != 0;
    std::uint8_t length = 0;
    if (!last) {
      from.get(length);
    }
    auto item = decode_item(kind, from.take(last ? from.left() : length));
    if (!from.good() || !item) {
      return std::nullopt;
    }
    frame.items.push_back(*std::move(item));
  }
  return frame;
}

std::vector<Item> split(const Item& item, std::size_t room) {
  if (size(item, true) <= room) {
    return {item};
  }
  Item part = item;
  part.content.clear();
  part.part.emplace();
  const std::size_t head = size(part, true);
  const std::size_t each = room > head ? room - head : 0;
  const std::size_t count = each == 0 ? 0 : (item.content.size() + each - 1) / each;
  if (item.part || count == 0 || !std::in_range<std::uint16_t>(count)) {
    throw std::invalid_argument("the item does not fit, in parts either");
  }
  std::vector<Item> parts;
  std::span<const std::byte> left{item.content};
  for (std::size_t number = 0; number < count; ++number) {
    const auto content = left.first(std::min(each, left.size()));
    left = left.subspan(content.size());
    part.part = {.number = static_cast<std::uint16_t>(number),
                 .of = static_cast<std::uint16_t>(count)};
    part.content.assign(content.begin(), content.end());
    parts.push_back(part);
  }
  return parts;
}

// Mission 1, holder 1, ID 3, who of the robots 1 to 16 it hears 2, then half a byte of cost for
// each of those in order, the first in the high half. Then 2 for each other: number and cost.
constexpr std::uint8_t kInBits = 16;

Bytes encode(const Beacon& beacon) {
  Writer out;
  out.put(beacon.mission, beacon.holder, static_cast<std::uint8_t>(beacon.id >> 16U),
          static_cast<std::uint16_t>(beacon.id));
  std::uint16_t bits = 0;
  std::vector<std::uint8_t> halves;
  Writer others;
  for (const auto& [robot, cost] : beacon.hears) {
    if (robot >= 1 && robot <= kInBits) {
      bits |= static_cast<std::uint16_t>(1U << (robot - 1U));
      halves.push_back(cost & 0x0fU);
    } else {
      others.put(robot, cost);
    }
  }
  out.put(bits);
  halves.resize(halves.size() + (halves.size() % 2));
  for (std::size_t at = 0; at < halves.size(); at += 2) {
    out.put(static_cast<std::uint8_t>((halves[at] << 4U) | halves[at + 1]));
  }
  out.put(others.take());
  return out.take();
}

std::optional<Beacon> decode_beacon(std::span<const std::byte> bytes) {
  Reader from{bytes};
  Beacon beacon;
  std::uint8_t high = 0;
  std::uint16_t low = 0;
  std::uint16_t bits = 0;
  from.get(beacon.mission, beacon.holder, high, low, bits);
  beacon.id = (std::uint32_t{high} << 16U) | low;
  std::uint8_t pair = 0;
  bool second = false;
  for (std::uint8_t robot = 1; robot <= kInBits; ++robot) {
    if (((bits >> (robot - 1U)) & 1U) != 0) {
      if (!second) {
        from.get(pair);
      }
      beacon.hears[robot] = second ? pair & 0x0fU : pair >> 4U;
      second = !second;
    }
  }
  while (from.good() && from.left() > 0) {
    std::uint8_t robot = 0;
    std::uint8_t cost = 0;
    from.get(robot, cost);
    beacon.hears[robot] = cost;
  }
  return from.good() ? std::optional{std::move(beacon)} : std::nullopt;
}

bool newer(const Copy& one, const Copy& other) {
  // How far an age may be off: half a step for each hop, on top of what the hops before made of it,
  // and half a second for a link that is not as fast as it says.
  const auto doubt = [](const Copy& copy) {
    const double half_step = std::log1p(kDay) / 255 / 2;
    return (std::expm1(copy.hops * half_step) * (1 + copy.age)) + 0.5;
  };
  if (std::abs(one.age - other.age) > doubt(one) + doubt(other)) {
    return one.age < other.age;
  }
  // The shorter way round: a number that has turned over is still the newer one.
  if (one.run != other.run) {
    return static_cast<std::int8_t>(one.run - other.run) > 0;
  }
  return static_cast<std::int16_t>(one.sequence - other.sequence) > 0;
}

}  // namespace poseidon::team
