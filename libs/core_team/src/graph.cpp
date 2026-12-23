#include "poseidon/core/team/graph.hpp"

#include <algorithm>
#include <optional>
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

bool Graph::set_heard(OwnLink link, const Ears& robots, double now) {
  links_[link].hears = robots;
  Ears best;
  for (const auto& [own, each] : links_) {
    for (const auto& [robot, ear] : each.hears) {
      const auto [least, is_first] = best.try_emplace(robot, ear);
      if (is_first || ear < least->second) {
        least->second = ear;
        heard_on_[robot] = link_in_frame(own);
      }
    }
  }
  Ears& hears = told_.at(number_).beacon.hears;
  if (hears == best) {
    return false;
  }
  std::swap(hears, best);
  renew(now);
  doubt_where_worse(number_, best);
  find_ways();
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
  const bool says_other = told.from == 0 || told.beacon != beacon;
  const Ears before = std::move(told.beacon.hears);
  told = {.beacon = std::move(beacon),
          .run = whose.run,
          .sequence = whose.sequence,
          .written = written,
          .hops = static_cast<std::uint8_t>(item.hops - 1),
          .from = from};
  doubt_where_worse(whose.source, before);
  const bool is_believed_again = believe(whose.source);
  const bool is_changed = says_other || is_believed_again;
  if (is_changed) {
    find_ways();
  }
  return is_changed;
}

bool Graph::forget(std::uint8_t robot) {
  const bool was_told = told_.erase(robot) > 0;
  std::erase_if(doubted_until_, [&](const auto& each) {
    return each.first.from == robot || each.first.to == robot;
  });
  find_ways();
  return was_told;
}

ValueId Graph::id_of(std::uint8_t source, const Told& told) {
  return {.source = source, .run = told.run, .sequence = told.sequence, .topic = kBeaconTopic};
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

BeaconsToSend Graph::to_send(OwnLink link, double now) {
  constexpr double kRenewedAfter = 1;
  if (now - told_.at(number_).written >= kRenewedAfter) {
    renew(now);
  }
  const auto& passed_on = links_[link].passed_on;
  BeaconsToSend beacons;
  for (const auto& [source, told] : told_) {
    const bool is_own = source == number_;
    const auto passed = passed_on.find(source);
    const bool is_done =
        told.hops == 0 ||
        (passed != passed_on.end() && std::get<ValueId>(passed->second.id) == id_of(source, told));
    if (is_done && !is_own) {
      continue;
    }
    const bool is_for_somebody = is_own || is_needed(link, source, told);
    Item item{.id = id_of(source, told),
              .hops = told.hops,
              .age = code_age(now - told.written),
              .part = {},
              .content = encode(told.beacon)};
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

void Graph::doubt_where_worse(std::uint8_t robot, const Ears& before) {
  constexpr double kHearerNoticesWithin = 4;
  const Told& told = told_.at(robot);
  for (const auto& [other, ear] : before) {
    const auto now = told.beacon.hears.find(other);
    const bool is_worse =
        now == told.beacon.hears.end() || (now->second.link != ear.link && now->second > ear);
    const double until = told.written + (kHearerNoticesWithin * cost_of(ear.cost));
    const auto hearer = told_.find(other);
    if (is_worse && hearer != told_.end() && hearer->second.written <= until) {
      doubted_until_[{.from = robot, .to = other}] = until;
    }
  }
}

bool Graph::believe(std::uint8_t hearer) {
  const double written = told_.at(hearer).written;
  return std::erase_if(doubted_until_, [&](const auto& each) {
           return each.first.to == hearer && written > each.second;
         }) > 0;
}

std::optional<Ear> Graph::ear_of(Direction direction, const Ear& said) const {
  if (!doubted_until_.contains(direction)) {
    return said;
  }
  const Ears& back = told_.at(direction.from).beacon.hears;
  const auto ear = back.find(direction.to);
  if (ear == back.end()) {
    return std::nullopt;
  }
  return Ear{.cost = ear->second.cost,
             .link = direction.from == number_ ? heard_on_.at(direction.to) : said.link};
}

void Graph::find_ways() {
  in_force_ = {number_};
  std::map<std::uint8_t, Ears> heard_by;
  for (std::vector<std::uint8_t> next{number_}; !next.empty();) {
    const std::uint8_t hearer = next.back();
    next.pop_back();
    for (const auto& [speaker, ear] : told_.at(hearer).beacon.hears) {
      if (const auto real = ear_of({.from = speaker, .to = hearer}, ear)) {
        heard_by[speaker].emplace(hearer, *real);
      }
      if (told_.contains(speaker) && in_force_.insert(speaker).second) {
        next.push_back(speaker);
      }
    }
  }
  ways_ = {{number_, {}}};
  std::set<std::pair<double, std::uint8_t>> open{{0, number_}};
  while (!open.empty()) {
    const std::uint8_t speaker = open.extract(open.begin()).value().second;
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
