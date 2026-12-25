#include "poseidon/core/team/parts.hpp"

#include <algorithm>
#include <variant>

namespace poseidon::team {

PartsToSend::Whose PartsToSend::whose(const Item& item) {
  const auto& value = std::get<ValueId>(item.id);
  return {value.source, value.topic};
}

std::optional<Item> PartsToSend::next(const Item& whole, double now, std::size_t room) {
  Cut& cut = cuts_[whose(whole)];
  if (cut.next == 0 || cut.room != room) {
    cut = {.whole = whole, .parts = split(whole, room), .room = room, .at = now};
  }
  if (cut.parts.empty()) {
    return std::nullopt;
  }
  Item part = cut.parts.at(cut.next);
  part.age = code_age(age_of(part.age) + now - cut.at);
  return part;
}

std::optional<Item> PartsToSend::sent(const Item& item) {
  if (!item.part) {
    cuts_.erase(whose(item));
    return item;
  }
  const auto cut = cuts_.find(whose(item));
  if (++cut->second.next < cut->second.parts.size()) {
    return std::nullopt;
  }
  return std::move(cuts_.extract(cut).mapped().whole);
}

PartsHeard::Opened::iterator PartsHeard::drop(Opened::iterator open) {
  bytes_ -= open->second.bytes;
  return open_.erase(open);
}

void PartsHeard::drop_old(double now) {
  for (auto open = open_.begin(); open != open_.end();) {
    open = now - open->second.last > kKeptFor ? drop(open) : std::next(open);
  }
  while (bytes_ > kMostBytes) {
    drop(std::ranges::min_element(open_, {}, [](const auto& each) { return each.second.last; }));
  }
}

std::optional<Item> PartsHeard::join(std::uint8_t link, const Item& part, double now) {
  if (!part.part) {
    return part;
  }
  const auto& whose = std::get<ValueId>(part.id);
  const auto [number, of] = *part.part;
  if (of > kMostParts) {
    return std::nullopt;
  }
  const Place place{link, whose.source, whose.topic};
  if (const auto other = open_.find(place);
      other != open_.end() && (other->second.id != whose || other->second.of != of)) {
    drop(other);
  }
  Open& open = open_[place];
  open.id = whose;
  open.of = of;
  open.last = now;
  if (open.parts.try_emplace(number, part.content).second) {
    const std::size_t more = part.content.size() + kBytesBesideContent;
    open.bytes += more;
    bytes_ += more;
  }
  if (open.parts.size() < of) {
    drop_old(now);
    return std::nullopt;
  }
  Item whole = part;
  whole.part.reset();
  whole.content.clear();
  for (const auto& [each, content] : open.parts) {
    whole.content.insert(whole.content.end(), content.begin(), content.end());
  }
  drop(open_.find(place));
  return whole;
}

}  // namespace poseidon::team
