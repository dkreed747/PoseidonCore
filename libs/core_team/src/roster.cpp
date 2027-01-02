#include "poseidon/core/team/roster.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <utility>
#include <variant>

#include "poseidon/core/team/wire.hpp"

namespace poseidon::team {
namespace {
constexpr std::size_t kMostShared = std::numeric_limits<std::uint8_t>::max() - kFirstShared + 1;
constexpr std::size_t kFrameHead = 3;
}  // namespace

Roster::Roster(const Registry& registry, const Self& self, Log log)
    : number_{self.number},
      run_{self.run},
      who_{.id = self.id, .authority = check_of(self.operators), .name = self.name, .role = ""},
      operators_{self.operators},
      log_{std::move(log)},
      graph_{self} {
  for (const IoManifest& platform : registry.ios()) {
    for (const auto* keys : {&platform.telemetry, &platform.commands}) {
      for (const Key& key : *keys) {
        if (!key.shared_max_age_s) {
          continue;
        }
        if (own_.size() == kMostShared) {
          throw std::invalid_argument(std::format("more than {} keys are shared", kMostShared));
        }
        own_.push_back({.key = key,
                        .topic = {.number = static_cast<std::uint8_t>(kFirstShared + own_.size()),
                                  .name_hash = name_hash(key.name),
                                  .type_hash = short_type_hash(key.type),
                                  .weight = 1,
                                  .max_age = code_limit(*key.shared_max_age_s)},
                        .content = {}});
      }
    }
  }
}

void Roster::set_role(const std::string& role) {
  if (std::exchange(who_.role, role) != role) {
    ++roles_;
  }
}

void Roster::set_reads(const std::set<std::string>& keys) {
  bool is_other = false;
  for (Own& own : own_) {
    const bool is_read = keys.contains(own.key.name);
    is_other = std::exchange(own.topic.is_read, is_read) != is_read || is_other;
  }
  if (is_other) {
    ++lists_of_topics_;
  }
}

void Roster::set_mission(MissionState state, double now) { graph_.set_mission(state, now); }

void Roster::set_holder(std::uint8_t number, double now) { graph_.set_holder(number, now); }

void Roster::set_silence(std::optional<double> until, double now) {
  if (until && *until <= now) {
    until.reset();
  }
  const auto before = graph_.silent_until();
  if (until == before) {
    return;
  }
  if (until && !before) {
    log_(std::format("goes silent for {:.0f} s at most, and only listens", *until - now));
  } else if (!until) {
    log_("speaks again");
  }
  for (auto& [link, turn] : turns_) {
    turn.said_last_word = false;
    turn.parts = {};
  }
  graph_.set_silence(until, now);
}

void Roster::tell(std::string_view key, const Value& value, double now) {
  const auto own = std::ranges::find(own_, key, [](const Own& each) { return each.key.name; });
  if (own != own_.end()) {
    own->content = pack(value, own->key.type);
    own->written = now;
    ++own->sequence;
  }
}

std::vector<Roster::Candidate> Roster::beacons(std::vector<Item> items) {
  std::vector<Candidate> all;
  for (Item& item : items) {
    const std::uint8_t source = std::get<ValueId>(item.id).source;
    all.push_back({.item = std::move(item),
                   .what = std::format("the beacon of robot {}", source),
                   .place = source});
  }
  return all;
}

Roster::Audience Roster::audience() const {
  Audience all;
  for (const std::uint8_t number : graph_.hearers() | std::views::keys) {
    const Robot& robot = robots_.at(number);
    all[number] = {.id = robot.id, .run = robot.stamps.at(kBeaconTopic).run};
  }
  return all;
}

void Roster::meet(Turn& turn, Audience audience) {
  const bool has_new_one = std::ranges::any_of(audience, [&turn](const auto& each) {
    const auto before = turn.audience.find(each.first);
    return before == turn.audience.end() || before->second != each.second;
  });
  turn.audience = std::move(audience);
  if (has_new_one) {
    turn.said.clear();
  }
}

Roster::ValuesToSend Roster::values(double now, const Turn& turn) const {
  const auto value = [this](std::uint8_t topic, std::uint16_t sequence, double age, Bytes content) {
    return Item{.id = ValueId{.source = number_, .run = run_, .sequence = sequence, .topic = topic},
                .age = code_age(age),
                .part = {},
                .content = std::move(content)};
  };
  std::vector<Topic> topics;
  std::ranges::transform(own_, std::back_inserter(topics), &Own::topic);
  ValuesToSend values;
  const auto is_said = [&turn](std::uint8_t topic, std::uint16_t sequence) {
    constexpr int kTimesInTurn = 5;
    const auto said = turn.said.find(topic);
    return said != turn.said.end() && said->second.sequence == sequence &&
           said->second.times >= kTimesInTurn;
  };
  std::vector<Candidate> read;
  for (std::size_t place = 0; place < own_.size(); ++place) {
    const Own& own = own_.at(place);
    if (!own.content || now - own.written > own.key.shared_max_age_s) {
      continue;
    }
    Item item = value(own.topic.number, own.sequence, now - own.written, *own.content);
    (is_read_by_a_neighbour(place) ? read : values.unread)
        .push_back({.item = std::move(item),
                    .what = "'" + own.key.name + "'",
                    .place = own.topic.number,
                    .max_age_s = own.key.shared_max_age_s.value_or(0)});
  }
  if (read.empty()) {
    read = std::exchange(values.unread, {});
  }
  values.wanted = std::move(read);
  const bool is_meeting = !is_said(kWhoTopic, roles_) || !is_said(kTopicsTopic, lists_of_topics_);
  for (Candidate& each : values.wanted) {
    each.has_its_turn = !is_meeting;
  }
  const auto say = [&](std::uint8_t topic, std::uint16_t sequence, std::string what,
                       Bytes content) {
    (is_said(topic, sequence) ? values.unread : values.wanted)
        .push_back({.item = value(topic, sequence, 0, std::move(content)),
                    .what = std::move(what),
                    .place = topic});
  };
  say(kWhoTopic, roles_, "its name", encode(who_));
  say(kTopicsTopic, lists_of_topics_, "its topics", encode(topics));
  return values;
}

bool Roster::is_read_by_a_neighbour(std::size_t own) const {
  return std::ranges::any_of(graph_.hearers() | std::views::keys, [&](std::uint8_t number) {
    const Robot& robot = robots_.at(number);
    const bool has_said_what_it_reads = robot.topics_run == robot.stamps.at(kBeaconTopic).run;
    return !has_said_what_it_reads || robot.reads.contains(own);
  });
}

std::uint8_t Roster::fill(Space& space, std::vector<Candidate> all, std::uint8_t first) {
  std::ranges::sort(all, {}, &Candidate::place);
  std::ranges::rotate(all, std::ranges::lower_bound(all, first, {}, &Candidate::place));
  std::optional<std::uint8_t> left_out;
  for (Candidate& each : all) {
    const std::size_t most = space.room - kFrameHead;
    if (size(each.item, true) > most) {
      auto part = space.parts->next(
          {.item = each.item, .max_age_s = each.max_age_s, .has_its_turn = each.has_its_turn},
          space.now, most);
      if (!part) {
        say_once(std::format(
            "{} takes {} bytes, and a link with frames of {} carries {} at most, "
            "so no robot gets it there",
            each.what, each.item.content.size(), space.room, most_in_parts(each.item, most)));
        continue;
      }
      if (space.parts->are_too_slow_for(each.item)) {
        say_once(std::format(
            "{} takes {} bytes, and three times in a row it was older than its {} s "
            "before all of it was sent over a link with frames of {}. Make it shorter or give it a "
            "longer max age",
            each.what, each.item.content.size(), each.max_age_s, space.room));
      }
      each.item = *std::move(part);
    }
    const std::size_t alone = size(each.item, true);
    if (space.is_closed || space.used + alone > space.room) {
      if (!left_out) {
        left_out = each.place;
      }
    } else {
      space.used += alone + 1;
      space.is_closed = alone - 1 > kMostBeforeLast;
      space.items.push_back(std::move(each.item));
    }
  }
  return left_out.value_or(first);
}

std::optional<std::vector<Item>> Roster::next_items(double now, OwnLink link, std::size_t room) {
  constexpr std::size_t kBeaconsLeadOneIn = 4;
  constexpr std::size_t kSpareLeadsOneIn = 16;
  constexpr std::size_t kUnreadLeadsOneIn = 16;
  Turn& turn = turns_[link];
  Space space{.parts = &turn.parts, .now = now, .room = room, .used = kFrameHead, .items = {}};
  meet(turn, audience());
  auto [wanted, unread] = values(now, turn);
  if (const auto until = graph_.silent_until(); until && now < *until) {
    if (turn.said_last_word) {
      return std::nullopt;
    }
    fill(space, beacons({graph_.own(now)}), 0);
    turn.next_value = fill(space, std::move(wanted), kTopicsTopic);
    turn.next_unread = fill(space, std::move(unread), turn.next_unread);
    turn.said_last_word = note_sent(link, space.items);
    return std::move(space.items);
  }
  const bool beacons_lead = turn.frame % kBeaconsLeadOneIn == 0;
  const bool spare_leads = turn.frame % kSpareLeadsOneIn == 0;
  const bool unread_leads = turn.frame % kUnreadLeadsOneIn == 1;
  const bool news_leads = turn.frame % kBeaconsLeadOneIn == kBeaconsLeadOneIn / 2;
  ++turn.frame;
  auto [news, repeats, spare] = graph_.to_send(link, now);
  if (news_leads) {
    turn.next_news = fill(space, beacons(std::move(news)), turn.next_news);
  } else {
    std::ranges::move(news, std::back_inserter(repeats));
  }
  if (unread_leads) {
    turn.next_unread = fill(space, unread, turn.next_unread);
  }
  if (!beacons_lead) {
    turn.next_value = fill(space, wanted, turn.next_value);
  }
  if (spare_leads) {
    turn.next_spare = fill(space, beacons(spare), turn.next_spare);
  }
  turn.next_beacon = fill(space, beacons(std::move(repeats)), turn.next_beacon);
  if (beacons_lead) {
    turn.next_value = fill(space, std::move(wanted), turn.next_value);
  }
  if (!spare_leads) {
    turn.next_spare = fill(space, beacons(std::move(spare)), turn.next_spare);
  }
  if (!unread_leads) {
    turn.next_unread = fill(space, std::move(unread), turn.next_unread);
  }
  note_sent(link, space.items);
  return std::move(space.items);
}

bool Roster::note_sent(OwnLink link, const std::vector<Item>& items) {
  Turn& turn = turns_.at(link);
  bool has_own_beacon = false;
  for (const Item& item : items) {
    const auto whole = turn.parts.sent(item);
    const auto& whose = std::get<ValueId>(item.id);
    if (!whole) {
      continue;
    }
    if (whose.topic == kBeaconTopic) {
      graph_.sent(link, *whole);
      has_own_beacon = has_own_beacon || whose.source == number_;
    } else if (whose.topic < kFirstShared) {
      TimesSent& said = turn.said[whose.topic];
      said = {.sequence = whose.sequence,
              .times = said.sequence == whose.sequence ? said.times + 1 : 1};
    }
  }
  return has_own_beacon;
}

void Roster::set_heard(OwnLink link, const Ears& robots, double now) {
  if (graph_.set_heard(link, robots, now)) {
    say_new_ways();
  }
}

void Roster::hear(const Frame& frame, double sent) {
  for (const Item& item : frame.items) {
    const auto* whose = std::get_if<ValueId>(&item.id);
    const bool is_beacon = whose != nullptr && whose->topic == kBeaconTopic;
    if (whose == nullptr || (whose->source != frame.sender && !is_beacon)) {
      continue;
    }
    Robot& robot = robots_[whose->source];
    if (robot.number_is_shared) {
      continue;
    }
    const auto whole = robots_[frame.sender].parts.join(frame.link, item, sent);
    if (!whole) {
      continue;
    }
    if (is_beacon) {
      take_beacon(frame.sender, robot, *whole, sent);
    } else {
      take(robot, *whose, *whole, sent);
    }
  }
  double& heard = robots_[frame.sender].heard;
  heard = std::max(heard, sent);
}

void Roster::take_beacon(std::uint8_t from, Robot& robot, const Item& item, double sent) {
  const auto& whose = std::get<ValueId>(item.id);
  auto beacon = decode_beacon(item.content);
  if (!beacon) {
    return;
  }
  if (whose.source == number_) {
    if (beacon->id != check_of(who_.id)) {
      say_once(
          std::format("another robot has the number {} too. Give each robot its own", number_));
    }
    return;
  }
  const Stamp now{.run = whose.run,
                  .sequence = whose.sequence,
                  .hops = item.hops,
                  .written = sent - age_of(item.age)};
  if (!is_from(whose.source, robot, beacon->id, now, sent)) {
    return;
  }
  const auto last = robot.stamps.find(kBeaconTopic);
  const bool has_restarted = last != robot.stamps.end() && last->second.run != now.run;
  if (!is_newer(robot, kBeaconTopic, now, sent)) {
    return;
  }
  if (has_restarted) {
    log_(std::format("robot {} has started again", whose.source));
  }
  robot.heard = std::max(robot.heard, now.written);
  take_silence(whose.source, *beacon, now, sent);
  if (graph_.take(from, item, *std::move(beacon), now.written)) {
    say_new_ways();
  }
}

void Roster::take_silence(std::uint8_t number, const Beacon& beacon, const Stamp& now,
                          double sent) {
  const bool was_silent = now.written < silent_until(number);
  if (beacon.silence) {
    if (!was_silent && sent < now.written + limit_of(*beacon.silence)) {
      log_(std::format("robot {} goes silent for {:.0f} s at most, and only listens", number,
                       limit_of(*beacon.silence)));
    }
  } else if (was_silent) {
    log_(std::format("robot {} speaks again", number));
  }
}

void Roster::say_new_ways() {
  const Ways& ways = graph_.ways();
  for (const auto& [robot, way] : ways) {
    const auto before = said_ways_.find(robot);
    if (before == said_ways_.end() || before->second.next != way.next) {
      log_(way.next == robot
               ? std::format("robot {} is reached directly", robot)
               : std::format("robot {} is reached through robot {}", robot, way.next));
    }
  }
  for (const auto& [robot, way] : said_ways_) {
    if (!ways.contains(robot)) {
      log_(std::format("robot {} is out of reach", robot));
    }
  }
  said_ways_ = ways;
}

void Roster::take(Robot& robot, const ValueId& whose, const Item& item, double sent) {
  const Stamp now{.run = whose.run,
                  .sequence = whose.sequence,
                  .hops = item.hops,
                  .written = sent - age_of(item.age)};
  if (whose.topic == kWhoTopic) {
    auto who = decode_who(item.content);
    if (who && is_from(whose.source, robot, check_of(who->id), now, sent) &&
        is_newer(robot, whose.topic, now, sent) && robot.who != who) {
      log_(std::format("robot {} is {}{}", whose.source, who->name,
                       who->role.empty() ? "" : ", with the role " + who->role));
      if (has_other_operators(*who)) {
        say_once(std::format(
            "robot {} has another list of operators in its authority file: a number, a name or "
            "a role differs. So who holds control of it is known by number only. Give both "
            "robots the same list",
            whose.source));
      }
      robot.who = std::move(who);
    }
  } else if (whose.topic == kTopicsTopic) {
    const auto topics = decode_topics(item.content);
    if (topics && is_newer(robot, whose.topic, now, sent)) {
      match(whose, robot, *topics);
    }
  } else if (const auto known = robot.topics.find(whose.topic);
             known != robot.topics.end() && robot.topics_run == whose.run) {
    auto value = unpack(item.content, own_.at(known->second).key.type);
    if (!value) {
      return;
    }
    Last& last = robot.values[known->second];
    if (is_newer(robot, whose.topic, now, sent)) {
      last.arrival = ++arrivals_;
      last.value = std::make_shared<const Stored>(*std::move(value));
    }
    last.written = robot.stamps.at(whose.topic).written;
  }
}

bool Roster::is_newer(Robot& robot, std::uint8_t topic, const Stamp& now, double sent) {
  const auto [found, first] = robot.stamps.try_emplace(topic, now);
  Stamp& last = found->second;
  const auto copy = [sent](const Stamp& stamp) {
    return Copy{.age = sent - stamp.written,
                .hops = stamp.hops,
                .run = stamp.run,
                .sequence = stamp.sequence};
  };
  if (first || newer(copy(now), copy(last))) {
    last = now;
    return true;
  }
  if (now.sequence == last.sequence && topic >= kFirstShared) {
    last.written = std::max(last.written, now.written);
  }
  return false;
}

bool Roster::is_from(std::uint8_t number, Robot& robot, std::uint32_t check, const Stamp& now,
                     double sent) {
  if (!robot.id) {
    robot.id = check;
    robot.id_since = now;
  }
  if (robot.id == check) {
    return !robot.number_is_shared;
  }
  const auto by_age_alone = [sent](const Stamp& stamp) {
    return Copy{.age = sent - stamp.written, .hops = stamp.hops};
  };
  if (!newer(by_age_alone(now), by_age_alone(robot.id_since))) {
    return false;
  }
  std::vector<std::uint32_t> before = std::move(robot.ids_before);
  const bool is_shared = std::ranges::contains(before, check);
  if (is_shared) {
    log_(
        std::format("two robots have the number {}, so nothing of either is read until this "
                    "Core starts again. Give each robot its own",
                    number));
  }
  before.push_back(*robot.id);
  robot = {};
  robot.id = check;
  robot.id_since = now;
  robot.ids_before = std::move(before);
  robot.number_is_shared = is_shared;
  if (graph_.forget(number)) {
    say_new_ways();
  }
  return !is_shared;
}

void Roster::match(const ValueId& whose, Robot& robot, const std::vector<Topic>& topics) {
  std::map<std::uint8_t, std::size_t> found;
  robot.reads.clear();
  for (const Topic& topic : topics) {
    for (std::size_t own = 0; own < own_.size(); ++own) {
      if (own_.at(own).topic.name_hash != topic.name_hash) {
        continue;
      }
      if (own_.at(own).topic.type_hash == topic.type_hash) {
        found.emplace(topic.number, own);
        if (topic.is_read) {
          robot.reads.insert(own);
        }
      } else {
        say_once(std::format("robot {} has another type for '{}', so its values are not read",
                             whose.source, own_.at(own).key.name));
      }
    }
  }
  const bool is_same_run = robot.topics_run == whose.run;
  robot.topics_run = whose.run;
  if (robot.topics != found) {
    robot.topics = std::move(found);
    std::erase_if(robot.values, [&](const auto& each) {
      return is_same_run || !std::ranges::contains(robot.topics | std::views::values, each.first);
    });
    std::erase_if(robot.stamps, [](const auto& each) { return each.first >= kFirstShared; });
  }
}

std::vector<Heard> Roster::last_of(const Wanted& wanted) {
  std::vector<Heard> all;
  const auto own =
      std::ranges::find(own_, wanted.key, [](const Own& each) { return each.key.name; });
  const auto place = static_cast<std::size_t>(std::distance(own_.begin(), own));
  bool has_robot = false;
  for (const auto& [number, robot] : robots_) {
    if (!robot.who || robot.who->role != wanted.role) {
      continue;
    }
    has_robot = true;
    if (robot.topics_run && !std::ranges::contains(robot.topics | std::views::values, place)) {
      say_once(std::format("{} has the role '{}' and does not share '{}'", robot.who->name,
                           wanted.role, wanted.key));
    }
    if (const auto found = robot.values.find(place); found != robot.values.end()) {
      const Last& last = found->second;
      all.push_back({.source = robot.who->id,
                     .arrival = last.arrival,
                     .value = last.value,
                     .written = last.written});
    }
  }
  if (!has_robot) {
    say_who_is_there_instead_of(wanted.role);
  }
  return all;
}

std::vector<Peer> Roster::peers(double now) const {
  std::vector<Peer> all;
  for (const auto& [number, robot] : robots_) {
    if (!robot.id || robot.number_is_shared) {
      continue;
    }
    Peer& peer = all.emplace_back();
    peer.number = number;
    peer.silent_s = now - robot.heard;
    if (robot.who) {
      peer.id = robot.who->id;
      peer.name = robot.who->name;
      peer.role = robot.who->role;
    }
    peer.direct = graph_.told_by(number_)->hears.contains(number);
    if (const auto way = ways().find(number); way != ways().end()) {
      peer.path = Path{.latency_s = way->second.latency_s};
    }
    if (const double until = silent_until(number); now < until) {
      peer.speaks_in_s = until - now;
    }
    if (const Beacon* beacon = graph_.told_by(number)) {
      peer.mission = mission_of(beacon->mission);
      peer.holder = holder_of(robot, *beacon);
    }
  }
  return all;
}

bool Roster::has_other_operators(const Who& who) const {
  return who.authority != 0 && who_.authority != 0 && who.authority != who_.authority;
}

std::optional<Holder> Roster::holder_of(const Robot& robot, const Beacon& beacon) const {
  if (beacon.holder == 0) {
    return std::nullopt;
  }
  Holder holder{.number = beacon.holder, .name = {}};
  const auto known = operators_.find(beacon.holder);
  if (known != operators_.end() && !(robot.who && has_other_operators(*robot.who))) {
    holder.name = known->second.name;
  }
  return holder;
}

void Roster::say_who_is_there_instead_of(const std::string& role) {
  std::string there;
  for (const auto& [number, robot] : robots_) {
    if (robot.who) {
      there += std::format("{}{} ({})", there.empty() ? "" : ", ", robot.who->name,
                           robot.who->role.empty() ? "no role" : robot.who->role);
    }
  }
  say_once(std::format("no robot has the role '{}'. Heard so far: {}", role,
                       there.empty() ? "none" : there));
}

void Roster::say_once(const std::string& what) {
  if (said_.insert(what).second) {
    log_(what);
  }
}

}  // namespace poseidon::team
