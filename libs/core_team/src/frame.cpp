#include "poseidon/core/team/frame.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

#include "poseidon/core/team/bytes.hpp"

namespace poseidon::team {
namespace {
constexpr unsigned kLast = 0x80;
constexpr unsigned kPart = 0x40;
constexpr unsigned kKindShift = 4;
constexpr unsigned kKind = 0x3;
constexpr unsigned kHopsMask = 0x0f;
constexpr double kDay = 86400;

void fields(auto&& does, auto& whose) {
  if constexpr (requires { whose.topic; }) {
    does(whose.source, whose.run, whose.sequence, whose.topic);
  } else if constexpr (requires { whose.target; }) {
    does(whose.oper, whose.target, whose.request, whose.operation, whose.of_use);
  } else {
    does(whose.robot, whose.oper, whose.request, whose.result);
  }
}

bool is_robot(std::uint8_t number) { return number >= 1 && number <= 254; }
bool is_robot_or_none(std::uint8_t number) { return number <= 254; }

bool in_range(const ValueId& whose) { return is_robot(whose.source); }
bool in_range(const CommandId& whose) {
  return is_robot_or_none(whose.oper) && is_robot(whose.target);
}
bool in_range(const ReplyId& whose) {
  return is_robot(whose.robot) && is_robot_or_none(whose.oper);
}
bool in_range(const Item& item) {
  return item.hops >= 1 && item.hops <= kHops && is_robot_or_none(item.carrier) &&
         (!item.part || item.part->number < item.part->of) &&
         std::visit([](const auto& whose) { return in_range(whose); }, item.id);
}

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
  }
  const auto content = from.take(from.left());
  item.content.assign(content.begin(), content.end());
  return from.good() && in_range(item) ? std::optional{std::move(item)} : std::nullopt;
}
}  // namespace

std::uint8_t code_age(double seconds) {
  if (std::isnan(seconds)) {
    return 0;
  }
  return static_cast<std::uint8_t>(
      std::lround(255 * std::log1p(std::clamp(seconds, 0.0, kDay)) / std::log1p(kDay)));
}
double age_of(std::uint8_t code) { return std::expm1(code * std::log1p(kDay) / 255); }

std::uint8_t code_limit(double seconds) {
  const bool endless = seconds == std::numeric_limits<double>::infinity();
  return endless ? 0 : std::max<std::uint8_t>(code_age(seconds), 1);
}
double limit_of(std::uint8_t code) {
  return code == 0 ? std::numeric_limits<double>::infinity() : age_of(code);
}

std::uint8_t code_silence(double seconds) {
  const std::uint8_t code = std::max<std::uint8_t>(code_age(seconds), 1);
  return code < 255 && age_of(code) < seconds ? code + 1 : code;
}

std::size_t size(const Item& item, bool last) { return body(item).size() + (last ? 1 : 2); }

constexpr unsigned kFrameLinkShift = 6;
constexpr std::uint8_t kVersionBits = 0x3f;

Bytes encode(const Frame& frame) {
  if (!is_robot(frame.sender) || frame.link > kMostLink ||
      !std::ranges::all_of(frame.items, [](const Item& item) { return in_range(item); })) {
    throw std::invalid_argument("a frame has a number out of its range");
  }
  Writer out;
  out.put(static_cast<std::uint8_t>((frame.link << kFrameLinkShift) | kVersion), frame.sender,
          frame.count);
  for (const Item& item : frame.items) {
    const bool last = &item == &frame.items.back();
    const Bytes rest = body(item);
    out.put(static_cast<std::uint8_t>((last ? kLast : 0) | (item.part ? kPart : 0) |
                                      (item.id.index() << kKindShift) | item.hops));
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

std::uint8_t claimed_version(std::span<const std::byte> bytes) {
  return bytes.empty() ? 0 : std::to_integer<std::uint8_t>(bytes.front()) & kVersionBits;
}

std::optional<Frame> decode(std::span<const std::byte> bytes) {
  Reader from{bytes};
  std::uint8_t version = 0;
  Frame frame;
  from.get(version, frame.sender, frame.count);
  if (!from.good() || (version & kVersionBits) != kVersion || !is_robot(frame.sender)) {
    return std::nullopt;
  }
  frame.link = version >> kFrameLinkShift;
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

namespace {
std::size_t room_in_part(Item part, std::size_t room) {
  part.content.clear();
  part.part.emplace();
  const std::size_t head = size(part, true);
  return room > head ? room - head : 0;
}
}  // namespace

std::size_t most_in_parts(const Item& item, std::size_t room) {
  return std::min(kMostContent, kMostParts * room_in_part(item, room));
}

std::vector<Item> split(const Item& item, std::size_t room) {
  if (size(item, true) <= room) {
    return {item};
  }
  if (item.part || item.content.empty() || item.content.size() > most_in_parts(item, room)) {
    return {};
  }
  Item part = item;
  const std::size_t each = room_in_part(item, room);
  const std::size_t count = (item.content.size() + each - 1) / each;
  const std::size_t even = (item.content.size() + count - 1) / count;
  std::vector<Item> parts;
  std::span<const std::byte> left{item.content};
  for (std::size_t number = 0; number < count; ++number) {
    const auto content = left.first(std::min(even, left.size()));
    left = left.subspan(content.size());
    part.part = {.number = static_cast<std::uint16_t>(number),
                 .of = static_cast<std::uint16_t>(count)};
    part.content.assign(content.begin(), content.end());
    parts.push_back(part);
  }
  return parts;
}

constexpr std::uint8_t kMostCost = 15;
constexpr std::uint8_t kInBits = 16;
constexpr std::uint8_t kHasLinks = 0x80;
constexpr std::uint8_t kIsSilent = 0x40;
constexpr unsigned kEarLinkShift = 4;
constexpr std::uint8_t kIsRead = 0x80;

namespace {
template <unsigned Width>
void put_packed(Writer& out, const std::vector<std::uint8_t>& numbers) {
  std::uint8_t byte = 0;
  unsigned free = 8;
  for (const std::uint8_t number : numbers) {
    free -= Width;
    byte |= static_cast<std::uint8_t>(number << free);
    if (free == 0) {
      out.put(std::exchange(byte, 0));
      free = 8;
    }
  }
  if (free < 8) {
    out.put(byte);
  }
}

template <unsigned Width>
std::vector<std::uint8_t> get_packed(Reader& from, std::size_t count) {
  std::vector<std::uint8_t> numbers;
  std::uint8_t byte = 0;
  while (numbers.size() < count) {
    if (numbers.size() % (8 / Width) == 0) {
      from.get(byte);
    }
    numbers.push_back(byte >> (8 - Width));
    byte = static_cast<std::uint8_t>(byte << Width);
  }
  return numbers;
}
}  // namespace

Bytes encode(const Beacon& beacon) {
  if (!is_robot_or_none(beacon.holder)) {
    throw std::invalid_argument("a beacon has a holder out of its range");
  }
  std::uint16_t bits = 0;
  std::vector<std::uint8_t> costs;
  std::vector<std::uint8_t> links;
  Writer others;
  for (const auto& [robot, ear] : beacon.hears) {
    if (!is_robot(robot) || ear.cost > kMostCost || ear.link > kMostLink) {
      throw std::invalid_argument("a beacon has a robot, a cost or a link out of its range");
    }
    if (robot <= kInBits) {
      bits |= static_cast<std::uint16_t>(1U << (robot - 1U));
      costs.push_back(ear.cost);
      links.push_back(ear.link);
    } else {
      others.put(robot, static_cast<std::uint8_t>((ear.link << kEarLinkShift) | ear.cost));
    }
  }
  if (beacon.mission >= kIsSilent || beacon.silence == 0) {
    throw std::invalid_argument("a beacon has a mission state or a silence out of its range");
  }
  const bool has_links = std::ranges::any_of(links, [](std::uint8_t link) { return link != 0; });
  Writer out;
  out.put(static_cast<std::uint8_t>(beacon.mission | (has_links ? kHasLinks : 0) |
                                    (beacon.silence ? kIsSilent : 0)),
          beacon.holder, static_cast<std::uint8_t>(beacon.id >> 16U),
          static_cast<std::uint16_t>(beacon.id), bits);
  put_packed<4>(out, costs);
  if (has_links) {
    put_packed<2>(out, links);
  }
  if (beacon.silence) {
    out.put(*beacon.silence);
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
  const auto count = static_cast<std::size_t>(std::popcount(bits));
  const auto costs = get_packed<4>(from, count);
  const bool has_links = (beacon.mission & kHasLinks) != 0;
  const bool is_silent = (beacon.mission & kIsSilent) != 0;
  beacon.mission &= static_cast<std::uint8_t>(~(kHasLinks | kIsSilent));
  const auto links = has_links ? get_packed<2>(from, count) : std::vector<std::uint8_t>(count);
  for (std::uint8_t robot = 1; robot <= kInBits; ++robot) {
    if (((bits >> (robot - 1U)) & 1U) != 0) {
      const std::size_t place = beacon.hears.size();
      beacon.hears[robot] = {.cost = costs.at(place), .link = links.at(place)};
    }
  }
  if (is_silent) {
    from.get(beacon.silence.emplace());
    if (beacon.silence == 0) {
      return std::nullopt;
    }
  }
  while (from.good() && from.left() > 0) {
    std::uint8_t robot = 0;
    std::uint8_t both = 0;
    from.get(robot, both);
    const Ear ear{.cost = static_cast<std::uint8_t>(both & kMostCost),
                  .link = static_cast<std::uint8_t>(both >> kEarLinkShift)};
    if (robot <= kInBits || !is_robot(robot) || ear.link > kMostLink ||
        !beacon.hears.emplace(robot, ear).second) {
      return std::nullopt;
    }
  }
  return from.good() && is_robot_or_none(beacon.holder) ? std::optional{std::move(beacon)}
                                                        : std::nullopt;
}

std::uint8_t code_mission(MissionState state) {
  return static_cast<std::uint8_t>(std::to_underlying(state) + 1);
}
std::optional<MissionState> mission_of(std::uint8_t code) {
  return code == 0 || code > code_mission(MissionState::Recovering)
             ? std::nullopt
             : std::optional{static_cast<MissionState>(code - 1)};
}

std::uint32_t check_of(const Id& robot) {
  Reader from{std::as_bytes(std::span{robot.bytes}.last<3>())};
  std::uint8_t high = 0;
  std::uint16_t low = 0;
  from.get(high, low);
  return (std::uint32_t{high} << 16U) | low;
}

namespace {
bool is_line(const std::string& text) {
  constexpr std::size_t kMost = 64;
  return text.size() <= kMost &&
         std::ranges::none_of(text, [](unsigned char byte) { return byte < 0x20 || byte == 0x7f; });
}
bool is_name_of_robot(const std::string& text) { return !text.empty() && is_line(text); }
}  // namespace

Bytes encode(const Who& who) {
  if (!is_name_of_robot(who.name)) {
    throw std::invalid_argument(
        "the robot's name must have 1 to 64 bytes and no line break or other control character");
  }
  if (!is_line(who.role)) {
    throw std::invalid_argument(
        "the robot's role must have up to 64 bytes and no line break or other control character");
  }
  Writer out;
  out.put(who.id);
  out.put(who.authority, static_cast<std::uint8_t>(who.name.size()));
  out.put(who.name);
  out.put(who.role);
  return out.take();
}

std::optional<Who> decode_who(std::span<const std::byte> bytes) {
  Reader from{bytes};
  Who who;
  from.get(who.id);
  std::uint8_t length = 0;
  from.get(who.authority, length);
  who.name = from.text(length);
  who.role = from.text(from.left());
  return from.good() && is_name_of_robot(who.name) && is_line(who.role)
             ? std::optional{std::move(who)}
             : std::nullopt;
}

Bytes encode(const std::vector<Topic>& topics) {
  Writer out;
  for (const Topic& topic : topics) {
    if (topic.weight >= kIsRead) {
      throw std::invalid_argument("a weight is below 128");
    }
    const auto weight = static_cast<std::uint8_t>(topic.weight | (topic.is_read ? kIsRead : 0));
    out.put(topic.number, topic.name_hash, topic.type_hash, weight, topic.max_age);
  }
  return out.take();
}

std::optional<std::vector<Topic>> decode_topics(std::span<const std::byte> bytes) {
  Reader from{bytes};
  std::vector<Topic> topics;
  while (from.left() > 0) {
    Topic topic;
    std::uint8_t weight = 0;
    from.get(topic.number, topic.name_hash, topic.type_hash, weight, topic.max_age);
    topic.is_read = (weight & kIsRead) != 0;
    topic.weight = weight & ~kIsRead;
    if (!from.good() || topic.number < kFirstShared ||
        std::ranges::contains(topics, topic.number, &Topic::number)) {
      return std::nullopt;
    }
    topics.push_back(topic);
  }
  return topics;
}

bool newer(const Copy& one, const Copy& other) {
  const auto doubt = [](const Copy& copy) {
    const double half_step = std::log1p(kDay) / 255 / 2;
    const int crossed = kHops + 1 - copy.hops;
    return (std::expm1(crossed * half_step) * (1 + copy.age)) + 0.5;
  };
  const bool told = std::min(one.age, other.age) < age_of(255);
  if (told && std::abs(one.age - other.age) > doubt(one) + doubt(other)) {
    return one.age < other.age;
  }
  if (one.run != other.run) {
    return static_cast<std::int8_t>(one.run - other.run) > 0;
  }
  return static_cast<std::int16_t>(one.sequence - other.sequence) > 0;
}

}  // namespace poseidon::team
