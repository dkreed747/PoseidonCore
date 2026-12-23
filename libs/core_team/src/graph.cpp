#include "poseidon/core/team/graph.hpp"

#include <algorithm>
#include <set>
#include <utility>
#include <variant>

#include "poseidon/core/team/neighbour.hpp"

namespace poseidon::team {

std::uint8_t link_in_frame(OwnLink link) {
  return static_cast<std::uint8_t>(std::min<std::size_t>(link.place, kMostLink));
}

Graph::Graph(const Self& self) : number_{self.number} {
  told_[number_].beacon.id = check_of(self.id);
  told_[number_].run = self.run;
  find_ways();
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

void Graph::set_silence(std::optional<double> until, double now) {
  silent_until_ = until;
  renew(now);
}

bool Graph::set_heard(OwnLink link, const Ears& robots, double now) {
  links_[link].hears = robots;
  Ears best;
  for (const auto& [own, each] : links_) {
    for (const auto& [robot, ear] : each.hears) {
      Ear& least = best.try_emplace(robot, ear).first->second;
      least = std::min(least, ear);
    }
  }
  Ears& hears = told_.at(number_).beacon.hears;
  now_ = now;
  if (hears != best) {
    hears = std::move(best);
    renew(now);
  } else if (now < first_silence_ends_) {
    return false;
  }
  find_ways();
  return true;
}

void Graph::renew(double now) {
  Told& own = told_.at(number_);
  own.written = now;
  ++own.sequence;
  own.beacon.silence = silent_until_ && now < *silent_until_
                           ? std::optional{code_silence(*silent_until_ - now)}
                           : std::nullopt;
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
  if (is_changed) {
    find_ways();
  }
  return is_changed;
}

bool Graph::forget(std::uint8_t robot) {
  const bool was_told = told_.erase(robot) > 0;
  find_ways();
  return was_told;
}

ValueId Graph::id_of(std::uint8_t source, const Told& told) {
  return {.source = source, .run = told.run, .sequence = told.sequence, .topic = kBeaconTopic};
}

Item Graph::item_of(std::uint8_t source, const Told& told, double now) {
  return {.id = id_of(source, told),
          .hops = told.hops,
          .age = code_age(now - told.written),
          .part = {},
          .content = encode(told.beacon)};
}

bool Graph::is_needed(OwnLink link, std::uint8_t source, const Told& told) const {
  return std::ranges::any_of(in_force_, [&](std::uint8_t robot) {
    if (robot == number_ || robot == source || robot == told.from) {
      return false;
    }
    const Ears& hears = told_.at(robot).beacon.hears;
    const auto own = hears.find(number_);
    return own != hears.end() && own->second.link == link_in_frame(link) &&
           !hears.contains(told.from);
  });
}

Item Graph::own(double now) {
  constexpr double kRenewedAfter = 1;
  const Told& told = told_.at(number_);
  if (now - told.written >= kRenewedAfter) {
    renew(now);
  }
  return item_of(number_, told, now);
}

BeaconsToSend Graph::to_send(OwnLink link, double now) {
  const auto& passed_on = links_[link].passed_on;
  BeaconsToSend beacons;
  for (const auto& [source, told] : told_) {
    const bool is_own = source == number_;
    Item item = is_own ? own(now) : item_of(source, told, now);
    const auto passed = passed_on.find(source);
    const bool is_passed_on =
        passed != passed_on.end() && std::get<ValueId>(passed->second.id) == id_of(source, told);
    const bool is_done = told.hops == 0 || (is_passed_on && now >= silent_until(source));
    if (is_done && !is_own) {
      continue;
    }
    const bool is_for_somebody = is_own || (!is_passed_on && is_needed(link, source, told));
    const bool is_news = passed == passed_on.end() || passed->second.content != item.content;
    std::vector<Item>& wanted = is_news ? beacons.news : beacons.repeats;
    (is_for_somebody ? wanted : beacons.spare).push_back(std::move(item));
  }
  return beacons;
}

void Graph::sent(OwnLink link, const Item& item) {
  links_[link].passed_on[std::get<ValueId>(item.id).source] = item;
}

const Beacon* Graph::told_by(std::uint8_t robot) const {
  const auto told = told_.find(robot);
  return told == told_.end() ? nullptr : &told->second.beacon;
}

double Graph::silent_until(std::uint8_t robot) const {
  const auto told = told_.find(robot);
  return told == told_.end() || !told->second.beacon.silence
             ? -std::numeric_limits<double>::infinity()
             : told->second.written + limit_of(*told->second.beacon.silence);
}

bool Graph::passes_on(std::uint8_t robot) const {
  const Beacon* told = told_by(robot);
  return robot == number_ || told == nullptr || !told->silence;
}

void Graph::put_silent_in_force() {
  first_silence_ends_ = std::numeric_limits<double>::infinity();
  for (const auto& [robot, told] : told_) {
    if (const double until = silent_until(robot); robot != number_ && now_ < until) {
      in_force_.insert(robot);
      first_silence_ends_ = std::min(first_silence_ends_, until);
    }
  }
}

void Graph::find_ways() {
  in_force_ = {number_};
  put_silent_in_force();
  std::map<std::uint8_t, Ears> heard_by;
  for (std::vector<std::uint8_t> next{in_force_.begin(), in_force_.end()}; !next.empty();) {
    const std::uint8_t hearer = next.back();
    next.pop_back();
    for (const auto& [speaker, ear] : told_.at(hearer).beacon.hears) {
      heard_by[speaker].emplace(hearer, ear);
      if (passes_on(hearer) && told_.contains(speaker) && in_force_.insert(speaker).second) {
        next.push_back(speaker);
      }
    }
  }
  ways_ = {{number_, {}}};
  std::set<std::pair<double, std::uint8_t>> open{{0, number_}};
  while (!open.empty()) {
    const std::uint8_t speaker = open.extract(open.begin()).value().second;
    if (!passes_on(speaker)) {
      continue;
    }
    const Way way = ways_.at(speaker);
    for (const auto& [hearer, ear] : heard_by[speaker]) {
      const bool is_first_hop = speaker == number_;
      const Way further{.next = is_first_hop ? hearer : way.next,
                        .latency_s = way.latency_s + cost_of(ear.cost),
                        .link = is_first_hop ? ear.link : way.link};
      const auto [known, is_first] = ways_.try_emplace(hearer, further);
      if (is_first || further.latency_s < known->second.latency_s) {
        open.erase({known->second.latency_s, hearer});
        open.emplace(further.latency_s, hearer);
        known->second = further;
      }
    }
  }
  ways_.erase(number_);
}

}  // namespace poseidon::team
