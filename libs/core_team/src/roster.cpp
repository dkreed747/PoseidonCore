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
  std::vector<Candidate> all{{.item = value(kWhoTopic, 0, 0, encode(who_)), .what = "its name"}};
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
    if (whose != nullptr && whose->source == frame.sender) {
      take(item, sent);
    }
  }
}

void Roster::take(const Item& item, double sent) {
  const auto* whose = std::get_if<ValueId>(&item.id);
  if (whose == nullptr || item.part) {
    return;
  }
  Robot& robot = robots_[whose->source];
  if (robot.number_is_shared_by_two) {
    return;
  }
  if (whose->topic == kWhoTopic) {
    if (auto who = decode_who(item.content)) {
      meet(whose->source, robot, *std::move(who));
    }
  } else if (whose->topic == kTopicsTopic) {
    if (const auto topics = decode_topics(item.content)) {
      match(whose->source, robot, *topics);
    }
  } else if (const auto known = robot.topics.find(whose->topic); known != robot.topics.end()) {
    keep(robot.values[known->second], own_.at(known->second).key.type, item,
         sent - age_of(item.age));
  }
}

void Roster::meet(std::uint8_t number, Robot& robot, Who who) {
  if (robot.who == who) {
    return;
  }
  if (robot.who && robot.who->id != who.id) {
    const bool shared_by_two = robot.id_before == who.id;
    if (shared_by_two) {
      log_(
          std::format("{} and {} both have the number {}, so nothing of either is read until this "
                      "Core starts again. Give each robot its own",
                      robot.who->name, who.name, number));
    }
    robot = {.who = {},
             .id_before = robot.who->id,
             .number_is_shared_by_two = shared_by_two,
             .topics = {},
             .values = {}};
    if (shared_by_two) {
      return;
    }
  }
  log_(std::format("robot {} is {}{}", number, who.name,
                   who.role.empty() ? "" : ", with the role " + who.role));
  robot.who = std::move(who);
}

void Roster::match(std::uint8_t number, Robot& robot, const std::vector<Topic>& topics) {
  robot.topics.clear();
  robot.has_told_topics = true;
  for (const Topic& topic : topics) {
    for (std::size_t own = 0; own < own_.size(); ++own) {
      if (own_.at(own).topic.name_hash != topic.name_hash) {
        continue;
      }
      if (own_.at(own).topic.type_hash == topic.type_hash) {
        robot.topics.emplace(topic.number, own);
      } else {
        say_once(std::format("robot {} has another type for '{}', so its values are not read",
                             number, own_.at(own).key.name));
      }
    }
  }
}

void Roster::keep(Copy& copy, const Type& type, const Item& item, double written) {
  const std::uint16_t sequence = std::get<ValueId>(item.id).sequence;
  if (copy.value && copy.sequence == sequence && copy.content == item.content) {
    copy.written = std::max(copy.written, written);
    return;
  }
  if (auto value = unpack(item.content, type)) {
    copy = {.sequence = sequence,
            .content = item.content,
            .arrival = ++arrivals_,
            .written = written,
            .value = std::make_shared<const Stored>(*std::move(value))};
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
      const Copy& copy = found->second;
      all.push_back({.source = robot.who->id,
                     .arrival = copy.arrival,
                     .value = copy.value,
                     .age = now - copy.written});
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
