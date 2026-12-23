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

Roster::Roster(const Registry& registry, Self self, Log log)
    : number_{self.number},
      who_{.id = self.id, .authority = 0, .name = std::move(self.name), .role = ""},
      log_{std::move(log)} {
  for (const IoManifest& platform : registry.ios()) {
    for (const auto* keys : {&platform.telemetry, &platform.commands}) {
      for (const Key& key : *keys) {
        if (!key.shared) {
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
                                  .max_age = code_limit(key.max_age_s)},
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

void Roster::tell(std::string_view key, const Value& value, double now) {
  const auto own = std::ranges::find(own_, key, [](const Own& each) { return each.key.name; });
  if (own != own_.end()) {
    own->content = pack(value, own->key.type);
    own->written = now;
    ++own->sequence;
  }
}

std::vector<Item> Roster::next_items(double now, Turn& turn, std::size_t room) {
  struct Candidate {
    Item item;
    std::string what;
  };
  const auto value = [this](std::uint8_t topic, std::uint16_t sequence, double age, Bytes content) {
    return Item{.id = ValueId{.source = number_, .run = 0, .sequence = sequence, .topic = topic},
                .age = code_age(age),
                .part = {},
                .content = std::move(content)};
  };
  std::vector<Candidate> all{
      {.item = value(kWhoTopic, roles_, 0, encode(who_)), .what = "its name"}};
  std::vector<Topic> topics;
  std::ranges::transform(own_, std::back_inserter(topics), &Own::topic);
  all.push_back({.item = value(kTopicsTopic, 0, 0, encode(topics)), .what = "its topics"});
  for (const Own& own : own_) {
    if (own.content && now - own.written <= own.key.max_age_s) {
      all.push_back({.item = value(own.topic.number, own.sequence, now - own.written, *own.content),
                     .what = "'" + own.key.name + "'"});
    }
  }

  std::vector<Item> chosen;
  std::size_t used = kFrameHead;
  const std::size_t first = turn.next;
  for (std::size_t step = 0; step < all.size(); ++step) {
    Candidate& next = all.at((first + step) % all.size());
    const std::size_t alone = size(next.item, true);
    if (kFrameHead + alone > room) {
      say_once(std::format("{} does not fit in a frame of {} bytes, so no robot gets it there",
                           next.what, room));
      continue;
    }
    if (used + alone > room) {
      turn.next = (first + step) % all.size();
      break;
    }
    used += alone + 1;
    chosen.push_back(std::move(next.item));
    if (alone - 1 > kMostBeforeLast) {
      turn.next = (first + step + 1) % all.size();
      break;
    }
  }
  return chosen;
}

void Roster::hear(const Frame& frame, double sent) {
  for (const Item& item : frame.items) {
    const auto* whose = std::get_if<ValueId>(&item.id);
    if (whose != nullptr && whose->source == frame.sender && !item.part) {
      take(*whose, item, sent);
    }
  }
}

void Roster::take(const ValueId& whose, const Item& item, double sent) {
  Robot& robot = robots_[whose.source];
  if (robot.number_is_shared) {
    return;
  }
  const double written = sent - age_of(item.age);
  if (whose.topic == kWhoTopic) {
    auto who = decode_who(item.content);
    if (who && !is_another(whose.source, robot, *who) && is_newer(robot, whose, written, sent) &&
        robot.who != who) {
      log_(std::format("robot {} is {}{}", whose.source, who->name,
                       who->role.empty() ? "" : ", with the role " + who->role));
      robot.who = std::move(who);
    }
  } else if (whose.topic == kTopicsTopic) {
    const auto topics = decode_topics(item.content);
    if (topics && is_newer(robot, whose, written, sent)) {
      match(whose.source, robot, *topics);
    }
  } else if (const auto known = robot.topics.find(whose.topic); known != robot.topics.end()) {
    auto value = unpack(item.content, own_.at(known->second).key.type);
    if (!value) {
      return;
    }
    Last& last = robot.values[known->second];
    if (is_newer(robot, whose, written, sent)) {
      last.arrival = ++arrivals_;
      last.value = std::make_shared<const Stored>(*std::move(value));
    }
    last.written = robot.stamps.at(whose.topic).written;
  }
}

bool Roster::is_newer(Robot& robot, const ValueId& whose, double written, double sent) {
  const Stamp now{.sequence = whose.sequence, .written = written};
  const auto [found, first] = robot.stamps.try_emplace(whose.topic, now);
  Stamp& last = found->second;
  const auto copy = [sent](const Stamp& stamp) {
    return Copy{.age = sent - stamp.written, .sequence = stamp.sequence};
  };
  if (first || newer(copy(now), copy(last))) {
    last = now;
    return true;
  }
  if (now.sequence == last.sequence) {
    last.written = std::max(last.written, now.written);
  }
  return false;
}

bool Roster::is_another(std::uint8_t number, Robot& robot, const Who& who) {
  if (robot.who && robot.who->id != who.id) {
    std::vector<Id> before = std::move(robot.ids_before);
    const bool is_shared = std::ranges::contains(before, who.id);
    if (is_shared) {
      log_(
          std::format("{} and {} both have the number {}, so nothing of either is read until "
                      "this Core starts again. Give each robot its own",
                      robot.who->name, who.name, number));
    }
    before.push_back(robot.who->id);
    robot = {};
    robot.ids_before = std::move(before);
    robot.number_is_shared = is_shared;
  }
  return robot.number_is_shared;
}

void Roster::match(std::uint8_t number, Robot& robot, const std::vector<Topic>& topics) {
  std::map<std::uint8_t, std::size_t> found;
  for (const Topic& topic : topics) {
    for (std::size_t own = 0; own < own_.size(); ++own) {
      if (own_.at(own).topic.name_hash != topic.name_hash) {
        continue;
      }
      if (own_.at(own).topic.type_hash == topic.type_hash) {
        found.emplace(topic.number, own);
      } else {
        say_once(std::format("robot {} has another type for '{}', so its values are not read",
                             number, own_.at(own).key.name));
      }
    }
  }
  robot.has_told_topics = true;
  if (robot.topics != found) {
    robot.topics = std::move(found);
    robot.values.clear();
    std::erase_if(robot.stamps, [](const auto& each) { return each.first >= kFirstShared; });
  }
}

std::vector<Heard> Roster::last_of(const Wanted& wanted, double now) {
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
    if (robot.has_told_topics && !std::ranges::contains(robot.topics | std::views::values, place)) {
      say_once(std::format("{} has the role '{}' and does not share '{}'", robot.who->name,
                           wanted.role, wanted.key));
    }
    if (const auto found = robot.values.find(place); found != robot.values.end()) {
      const Last& last = found->second;
      all.push_back({.source = robot.who->id,
                     .arrival = last.arrival,
                     .value = last.value,
                     .age = now - last.written});
    }
  }
  if (!has_robot) {
    say_who_is_there_instead_of(wanted.role);
  }
  return all;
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
