#include "poseidon/core/team/graph.hpp"

#include <algorithm>
#include <ranges>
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
  const Ears before = std::exchange(links_[link].hears, robots);
  const bool starts_a_doubt = doubt_own_link(link, before, now);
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
  now_ = now;
  const bool says_other = hears != best;
  if (says_other) {
    hears = std::move(best);
    renew(now);
  }
  return (says_other || starts_a_doubt || now >= first_silence_ends_) && find_ways();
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
  const bool says_other = told.from == 0 || told.beacon != beacon;
  const Ears before = std::move(told.beacon.hears);
  told = {.beacon = std::move(beacon),
          .run = whose.run,
          .sequence = whose.sequence,
          .written = written,
          .hops = static_cast<std::uint8_t>(item.hops - 1),
          .from = from,
          .lost = std::move(told.lost)};
  doubt_where_worse(whose.source, before);
  const bool ends_a_doubt = end_doubts();
  return (says_other || ends_a_doubt) && find_ways();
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
  const auto own = heard_by_.find(number_);
  return own != heard_by_.end() && std::ranges::any_of(own->second, [&](const auto& each) {
           const auto& [robot, ear] = each;
           return robot != source && robot != told.from && ear.link == link_in_frame(link) &&
                  !told_.at(robot).beacon.hears.contains(told.from);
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

std::set<std::uint8_t> Graph::in_force_by_own_word() {
  std::set<std::uint8_t> in_force{number_};
  first_silence_ends_ = std::numeric_limits<double>::infinity();
  for (const auto& [robot, told] : told_) {
    if (const double until = silent_until(robot); robot != number_ && now_ < until) {
      in_force.insert(robot);
      first_silence_ends_ = std::min(first_silence_ends_, until);
    }
  }
  return in_force;
}

bool Graph::doubt_own_link(OwnLink link, const Ears& before, double now) {
  bool starts = false;
  for (const auto& [robot, ear] : before) {
    const auto told = told_.find(robot);
    if (links_.at(link).hears.contains(robot) || told == told_.end()) {
      continue;
    }
    const auto said = told->second.beacon.hears.find(number_);
    if (said != told->second.beacon.hears.end() && said->second.link == link_in_frame(link)) {
      told_.at(number_).lost[robot] = {.at = now, .cost = ear.cost, .own = said->second.link};
      starts = true;
    }
  }
  return starts;
}

void Graph::doubt_where_worse(std::uint8_t robot, const Ears& before) {
  Told& told = told_.at(robot);
  for (const auto& [other, ear] : before) {
    const auto now = told.beacon.hears.find(other);
    if (now == told.beacon.hears.end() || (now->second.link != ear.link && now->second > ear)) {
      told.lost[other] = {.at = told.written, .cost = ear.cost, .own = {}};
    }
  }
}

bool Graph::end_doubts() {
  bool ends = false;
  for (auto& [speaker, told] : told_) {
    ends = std::erase_if(told.lost,
                         [&, speaker = speaker](const auto& each) {
                           const auto hearer = told_.find(each.first);
                           return hearer == told_.end() ||
                                  is_over(each.second, speaker, hearer->second);
                         }) > 0 ||
           ends;
  }
  return ends;
}

bool Graph::is_over(const Loss& loss, std::uint8_t speaker, const Told& hearer) {
  constexpr double kNoticesWithin = 4;
  constexpr double kNoticesWithinWhenItMissesMore = 20;
  const Ears& hears = hearer.beacon.hears;
  const auto said = hears.find(speaker);
  const bool misses_more =
      said != hears.end() && said->second.link == loss.own && said->second.cost > loss.cost;
  const double wait = misses_more ? kNoticesWithinWhenItMissesMore * cost_of(said->second.cost)
                                  : kNoticesWithin * cost_of(loss.cost);
  return hearer.written > loss.at + wait;
}

Ear Graph::ear_of(std::uint8_t speaker, std::uint8_t hearer) const {
  constexpr std::uint8_t kLastResort = 15;
  const Ear& said = told_.at(hearer).beacon.hears.at(speaker);
  const auto told = told_.find(speaker);
  if (!passes_on(hearer) || told == told_.end() || !told->second.lost.contains(hearer)) {
    return said;
  }
  const Ears& back = told->second.beacon.hears;
  const auto ear = back.find(hearer);
  if (ear == back.end()) {
    return {.cost = kLastResort, .link = said.link};
  }
  return {.cost = ear->second.cost, .link = speaker == number_ ? heard_on_.at(hearer) : said.link};
}

bool Graph::find_ways() {
  std::set<std::uint8_t> in_force = in_force_by_own_word();
  heard_by_.clear();
  for (std::vector<std::uint8_t> next{in_force.begin(), in_force.end()}; !next.empty();) {
    const std::uint8_t hearer = next.back();
    next.pop_back();
    for (const std::uint8_t speaker : told_.at(hearer).beacon.hears | std::views::keys) {
      heard_by_[speaker].emplace(hearer, ear_of(speaker, hearer));
      if (passes_on(hearer) && told_.contains(speaker) && in_force.insert(speaker).second) {
        next.push_back(speaker);
      }
    }
  }
  const Ways before = std::move(ways_);
  ways_ = {{number_, {}}};
  std::set<std::pair<double, std::uint8_t>> open{{0, number_}};
  while (!open.empty()) {
    const std::uint8_t speaker = open.extract(open.begin()).value().second;
    if (!passes_on(speaker)) {
      continue;
    }
    const Way way = ways_.at(speaker);
    for (const auto& [hearer, ear] : heard_by_[speaker]) {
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
  return ways_ != before;
}

}  // namespace poseidon::team
