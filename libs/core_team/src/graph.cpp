#include "poseidon/core/team/graph.hpp"

#include <algorithm>
#include <set>
#include <utility>
#include <variant>

#include "poseidon/core/team/neighbour.hpp"

namespace poseidon::team {

Graph::Graph(const Self& self) : number_{self.number} {
  told_[number_].beacon.id = check_of(self.id);
  told_[number_].run = self.run;
}

void Graph::set_mission(MissionState state, double now) {
  std::uint8_t& mission = told_.at(number_).beacon.mission;
  if (mission != code_mission(state)) {
    mission = code_mission(state);
    renew(now);
  }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void Graph::set_holder(std::uint8_t number, double now) {
  if (std::exchange(told_.at(number_).beacon.holder, number) != number) {
    renew(now);
  }
}

bool Graph::set_heard(const std::string& link, const Steps& robots, double now) {
  links_[link].hears = robots;
  Steps best;
  for (const auto& [name, each] : links_) {
    for (const auto& [robot, step] : each.hears) {
      std::uint8_t& least = best.try_emplace(robot, step).first->second;
      least = std::min(least, step);
    }
  }
  Steps& hears = told_.at(number_).beacon.hears;
  if (hears == best) {
    return false;
  }
  hears = std::move(best);
  renew(now);
  return true;
}

void Graph::renew(double now) {
  Told& own = told_.at(number_);
  own.written = now;
  ++own.sequence;
}

bool Graph::take(std::uint8_t from, const Item& item, Beacon beacon, double written) {
  const auto& whose = std::get<ValueId>(item.id);
  Told& told = told_[whose.source];
  const bool is_changed = told.from == 0 || told.beacon != beacon;
  told = {.beacon = std::move(beacon),
          .run = whose.run,
          .sequence = whose.sequence,
          .written = written,
          .hops = static_cast<std::uint8_t>(item.hops - 1),
          .from = from};
  return is_changed;
}

bool Graph::forget(std::uint8_t robot) { return told_.erase(robot) > 0; }

ValueId Graph::id_of(std::uint8_t source, const Told& told) {
  return {.source = source, .run = told.run, .sequence = told.sequence, .topic = kBeaconTopic};
}

bool Graph::is_needed(const Link& link, std::uint8_t source, const Told& told) const {
  const auto passed = link.passed_on.find(source);
  if (told.hops == 0 || (passed != link.passed_on.end() && passed->second == id_of(source, told))) {
    return false;
  }
  return std::ranges::any_of(link.hears, [&](const auto& each) {
    const std::uint8_t robot = each.first;
    return robot != told.from && !step_between(robot, told.from);
  });
}

std::vector<Item> Graph::to_send(const std::string& link, double now) {
  constexpr double kRenewedAfter = 1;
  if (now - told_.at(number_).written >= kRenewedAfter) {
    renew(now);
  }
  std::vector<Item> items;
  for (const auto& [source, told] : told_) {
    if (source == number_ || is_needed(links_[link], source, told)) {
      items.push_back({.id = id_of(source, told),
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
  links_[link].passed_on[whose.source] = whose;
}

std::optional<std::uint8_t> Graph::step_between(std::uint8_t one, std::uint8_t other) const {
  std::uint8_t worse = 0;
  for (const auto& [hearer, heard] : {std::pair{one, other}, std::pair{other, one}}) {
    const auto told = told_.find(hearer);
    if (told == told_.end() || !told->second.beacon.hears.contains(heard)) {
      return std::nullopt;
    }
    worse = std::max(worse, told->second.beacon.hears.at(heard));
  }
  return worse;
}

const Beacon* Graph::told_by(std::uint8_t robot) const {
  const auto told = told_.find(robot);
  return told == told_.end() ? nullptr : &told->second.beacon;
}

Ways Graph::ways() const {
  Ways best{{number_, {}}};
  std::set<std::pair<double, std::uint8_t>> open{{0, number_}};
  while (!open.empty()) {
    const std::uint8_t robot = open.extract(open.begin()).value().second;
    const Way way = best.at(robot);
    for (const auto& [other, heard] : told_.at(robot).beacon.hears) {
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
