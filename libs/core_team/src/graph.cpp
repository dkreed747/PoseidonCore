#include "poseidon/core/team/graph.hpp"

#include <algorithm>
#include <set>
#include <utility>
#include <variant>

#include "poseidon/core/team/neighbour.hpp"

namespace poseidon::team {

Graph::Graph(std::uint8_t number, std::uint32_t check) : number_{number} {
  told_[number].beacon.id = check;
}

bool Graph::link_hears(const std::string& link, const Steps& robots, double now) {
  links_[link].hears = robots;
  Steps best;
  for (const auto& [name, each] : links_) {
    for (const auto& [robot, step] : each.hears) {
      std::uint8_t& least = best.try_emplace(robot, step).first->second;
      least = std::min(least, step);
    }
  }
  Told& own = told_.at(number_);
  const bool is_changed = own.beacon.hears != best;
  if (is_changed || own.sequence == 0 || now - own.written >= 1) {
    own.beacon.hears = std::move(best);
    own.written = now;
    ++own.sequence;
  }
  return is_changed;
}

bool Graph::take(std::uint8_t from, const Item& item, Beacon beacon, double written) {
  const auto& whose = std::get<ValueId>(item.id);
  Told& told = told_[whose.source];
  const bool is_changed = told.from == 0 || told.beacon != beacon;
  told = {.beacon = std::move(beacon),
          .sequence = whose.sequence,
          .written = written,
          .hops = static_cast<std::uint8_t>(item.hops - 1),
          .from = from};
  return is_changed;
}

bool Graph::forget(std::uint8_t robot) { return told_.erase(robot) > 0; }

bool Graph::is_needed(const Link& link, std::uint8_t source, const Told& told) const {
  const auto passed = link.passed_on.find(source);
  if (told.hops == 0 || (passed != link.passed_on.end() && passed->second == told.sequence)) {
    return false;
  }
  return std::ranges::any_of(link.hears, [&](const auto& each) {
    const std::uint8_t robot = each.first;
    return robot != source && robot != told.from && !step_between(robot, told.from);
  });
}

std::vector<Item> Graph::to_send(const std::string& link, double now) const {
  std::vector<Item> items;
  for (const auto& [source, told] : told_) {
    if (source == number_ || is_needed(links_.at(link), source, told)) {
      items.push_back(
          {.id =
               ValueId{
                   .source = source, .run = 0, .sequence = told.sequence, .topic = kBeaconTopic},
           .hops = told.hops,
           .age = code_age(now - told.written),
           .part = {},
           .content = encode(told.beacon)});
    }
  }
  return items;
}

void Graph::sent(const std::string& link, const Item& item) {
  const auto& whose = std::get<ValueId>(item.id);
  links_.at(link).passed_on[whose.source] = whose.sequence;
}

std::optional<std::uint8_t> Graph::step_between(std::uint8_t one, std::uint8_t other) const {
  std::optional<std::uint8_t> worse;
  for (const auto& [hearer, heard] : {std::pair{one, other}, std::pair{other, one}}) {
    const auto told = told_.find(hearer);
    if (told == told_.end()) {
      continue;
    }
    const auto step = told->second.beacon.hears.find(heard);
    if (step == told->second.beacon.hears.end()) {
      return std::nullopt;
    }
    worse = std::max(worse.value_or(0), step->second);
  }
  return worse;
}

Ways Graph::ways() const {
  Ways best{{number_, {}}};
  std::set<std::pair<double, std::uint8_t>> open{{0, number_}};
  while (!open.empty()) {
    const std::uint8_t robot = open.extract(open.begin()).value().second;
    const auto told = told_.find(robot);
    if (told == told_.end()) {
      continue;
    }
    const Way way = best.at(robot);
    for (const auto& [other, heard] : told->second.beacon.hears) {
      const auto step = step_between(robot, other);
      if (!step) {
        continue;
      }
      const Way further{.next = robot == number_ ? other : way.next,
                        .latency_s = way.latency_s + cost_of(*step)};
      const auto [known, is_first] = best.try_emplace(other, further);
      if (is_first || further.latency_s < known->second.latency_s) {
        open.erase({known->second.latency_s, other});
        open.emplace(further.latency_s, other);
        known->second = further;
      }
    }
  }
  best.erase(number_);
  return best;
}

}  // namespace poseidon::team
