#include "poseidon/core/team/parts.hpp"

#include <algorithm>
#include <variant>

namespace poseidon::team {

PartsToSend::Whose PartsToSend::whose(const Item& item) {
  const auto& value = std::get<ValueId>(item.id);
  return {value.source, value.topic};
}

std::optional<Item> PartsToSend::next(const Whole& whole, double now, std::size_t room) {
  Cut& cut = cuts_[whose(whole.item)];
  const bool is_late = cut.next > 0 && age_of(cut.whole.age) + now - cut.at > whole.max_age_s;
  if (is_late && whole.has_its_turn) {
    ++late_[whose(whole.item)];
  }
  if (cut.next == 0 || is_late || size(cut.parts.front(), true) > room) {
    cut = {.whole = whole.item, .parts = split(whole.item, room), .at = now};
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
    late_.erase(whose(item));
    return item;
  }
  const auto cut = cuts_.find(whose(item));
  if (++cut->second.next < cut->second.parts.size()) {
    return std::nullopt;
  }
  late_.erase(whose(item));
  return std::move(cuts_.extract(cut).mapped().whole);
}

bool PartsToSend::are_too_slow_for(const Item& item) const {
  constexpr int kTimesInARow = 3;
  const auto late = late_.find(whose(item));
  return late != late_.end() && late->second >= kTimesInARow;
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
    const Open& before = other->second;
    if (before.id != whose && !newer({.age = age_of(part.age),
                                      .hops = part.hops,
                                      .run = whose.run,
                                      .sequence = whose.sequence},
                                     {.age = now - before.written,
                                      .hops = before.hops,
                                      .run = before.id.run,
                                      .sequence = before.id.sequence})) {
      return std::nullopt;
    }
    drop(other);
  }
  Open& open = open_[place];
  open.id = whose;
  open.hops = part.hops;
  open.written = now - age_of(part.age);
  open.of = of;
  open.last = now;
  if (open.parts.try_emplace(number, part.content).second) {
    const std::size_t more = part.content.size() + kBytesBesideContent;
    open.bytes += more;
    bytes_ += more;
  }
  if (open.bytes > kMostContent + (open.parts.size() * kBytesBesideContent)) {
    drop(open_.find(place));
    return std::nullopt;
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
