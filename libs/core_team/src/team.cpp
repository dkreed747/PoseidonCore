#include "poseidon/core/team/team.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/team/frame.hpp"

namespace poseidon {
namespace {
const LinkManifest& taken_type(const Registry& registry, Settings& settings) {
  std::string known;
  const auto type = settings.extract("type");
  for (const LinkManifest& manifest : registry.links()) {
    if (!type.empty() && type.mapped() == Value{manifest.name}) {
      return manifest;
    }
    known += (known.empty() ? "" : ", ") + manifest.name;
  }
  throw std::invalid_argument("needs a 'type' that a plugin has: " +
                              (known.empty() ? "none has any" : known));
}

void check(const Capacity& capacity) {
  if (capacity.frame < team::kLeastFrame || capacity.frame > team::kMostFrame) {
    throw std::invalid_argument(std::format("carries {} bytes in a frame, not from {} to {}",
                                            capacity.frame, team::kLeastFrame, team::kMostFrame));
  }
  const bool timed = std::isfinite(capacity.turn_s) && capacity.turn_s > 0 &&
                     std::isfinite(capacity.air_s) && capacity.air_s >= 0;
  if (!timed) {
    throw std::invalid_argument("does not say how long its turns and its frames take");
  }
}
}  // namespace

struct Team::Shared {
  Shared(const Registry& registry, const team::Self& self, const Log& log, Clock clock)
      : now{std::move(clock)}, roster{registry, self, log} {}
  const Clock now;
  std::mutex mutex;
  team::Roster roster;
  bool may_speak = false;
};

class Team::Edge final : public Mesh {
 public:
  Edge(Shared& shared, std::string name, team::OwnLink place, std::uint8_t number, Log log)
      : shared_{&shared},
        name_{std::move(name)},
        place_{place},
        number_{number},
        log_{std::move(log)} {}
  Edge(const Edge&) = delete;
  Edge& operator=(const Edge&) = delete;
  Edge(Edge&&) = delete;
  Edge& operator=(Edge&&) = delete;
  ~Edge() override {
    made_ = nullptr;
    link_.reset();
  }

  void open(const LinkManifest& manifest, const Settings& settings) {
    link_ = manifest.make(*this, settings);
    if (link_ == nullptr) {
      throw std::invalid_argument("was not made by its plugin");
    }
    const Capacity can = link_->capacity();
    check(can);
    {
      const std::scoped_lock lock{mutex_};
      can_ = can;
    }
    made_ = link_.get();
  }

  std::vector<std::byte> next_frame() override {
    const Link* link = made_;
    if (link == nullptr) {
      return {};
    }
    const Capacity can = link->capacity();
    const double now = shared_->now();
    const std::scoped_lock lock{mutex_, shared_->mutex};
    can_ = can;
    if (!shared_->may_speak) {
      return {};
    }
    auto items = shared_->roster.next_items(now, place_, can.frame);
    if (!items) {
      return {};
    }
    return encode(team::Frame{.sender = number_,
                              .link = team::link_in_frame(place_),
                              .count = ++count_,
                              .items = *std::move(items)});
  }

  void hear(std::span<const std::byte> bytes) override {
    const Link* link = made_;
    if (link == nullptr) {
      return;
    }
    const Capacity can = link->capacity();
    const auto frame = bytes.size() > team::kMostFrame ? std::nullopt : team::decode(bytes);
    const double now = shared_->now();
    const std::scoped_lock lock{mutex_};
    can_ = can;
    const std::uint8_t version = team::claimed_version(bytes);
    if (!frame && version != 0 && version != team::kVersion) {
      say_once(
          said_version_.at(version),
          std::format("got {} bytes that are noise, or a frame of version {} from a robot with "
                      "another release of Poseidon: this one has version {}, and all robots "
                      "of a team need the same",
                      bytes.size(), version, team::kVersion));
    } else if (!frame) {
      say_once(said_noise_,
               std::format("got {} bytes that are no frame of this version", bytes.size()));
    } else if (frame->sender == number_) {
      say_once(said_echo_,
               std::format("hears itself, or another robot with its number {}", number_));
    } else if (meet(*frame, now)) {
      const std::scoped_lock both{shared_->mutex};
      shared_->roster.set_heard(place_, ears(), now);
      shared_->roster.hear(*frame, now - std::max(0.0, can.air_s));
    }
  }

  [[nodiscard]] std::map<std::uint8_t, team::Neighbour> heard() const {
    const std::scoped_lock lock{mutex_};
    std::map<std::uint8_t, team::Neighbour> heard;
    for (const auto& [robot, link] : present_) {
      heard.emplace(robot, neighbours_.at(robot));
    }
    return heard;
  }

  void look_for_lost() {
    const double now = shared_->now();
    const std::scoped_lock lock{mutex_, shared_->mutex};
    std::erase_if(present_, [&](const auto& each) {
      const std::uint8_t robot = each.first;
      const bool is_lost =
          neighbours_.at(robot).is_lost(now, can_, shared_->roster.silent_until(robot));
      if (is_lost) {
        say(std::format("no longer hears robot {}", robot));
      }
      return is_lost;
    });
    shared_->roster.set_heard(place_, ears(), now);
  }

 private:
  [[nodiscard]] team::Ears ears() const {
    team::Ears ears;
    for (const auto& [robot, link] : present_) {
      ears[robot] = {.cost = neighbours_.at(robot).step(), .link = link};
    }
    return ears;
  }

  void say(const std::string& what) { log_(std::format("link {}: {}", name_, what)); }
  void say_once(bool& said, const std::string& what) {
    if (!std::exchange(said, true)) {
      say(what);
    }
  }

  bool meet(const team::Frame& frame, double now) {
    if (present_.insert_or_assign(frame.sender, frame.link).second) {
      say(std::format("hears robot {}", frame.sender));
    }
    const bool is_heard = neighbours_[frame.sender].hear(now, can_, frame.count);
    if (!is_heard) {
      say_once(said_flood_,
               std::format("robot {} sends far more frames than the link has turns, so "
                           "some are dropped",
                           frame.sender));
    }
    return is_heard;
  }

  Shared* shared_;
  std::string name_;
  team::OwnLink place_;
  std::uint8_t number_;
  Log log_;
  mutable std::mutex mutex_;
  std::uint8_t count_ = 0;
  bool said_noise_ = false;
  std::array<bool, 64> said_version_{};
  bool said_echo_ = false;
  bool said_flood_ = false;
  Capacity can_{};
  std::map<std::uint8_t, team::Neighbour> neighbours_;
  std::map<std::uint8_t, std::uint8_t> present_;
  std::atomic<const Link*> made_{nullptr};
  std::unique_ptr<Link> link_;
};

Team::Team(const Registry& registry, const Settings& links, const team::Self& self, const Log& log,
           Clock clock)
    : shared_{std::make_unique<Shared>(registry, self, log, std::move(clock))} {
  for (const auto& [name, entry] : links) {
    try {
      Settings settings;
      if (const auto* fields = std::get_if<Record>(&entry)) {
        for (const Field& field : *fields) {
          if (!settings.emplace(field.name, field.value).second) {
            throw std::invalid_argument("has '" + field.name + "' twice");
          }
        }
      }
      const LinkManifest& manifest = taken_type(registry, settings);
      edges_
          .emplace(name, std::make_unique<Edge>(*shared_, name, team::OwnLink{edges_.size()},
                                                self.number, log))
          .first->second->open(manifest, settings);
    } catch (const std::exception& error) {
      throw std::invalid_argument(std::format("link '{}': {}", name, error.what()));
    }
  }
}
Team::~Team() = default;

double Team::steady_seconds() {
  return std::chrono::duration<double>{std::chrono::steady_clock::now().time_since_epoch()}.count();
}

void Team::look_for_lost() {
  for (const auto& [name, edge] : edges_) {
    edge->look_for_lost();
  }
}

void Team::tell_role(const std::string& role) {
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.set_role(role);
}

void Team::tell_reads(const std::set<std::string>& keys) {
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.set_reads(keys);
}

void Team::tell_mission(team::MissionState state) {
  const double now = shared_->now();
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.set_mission(state, now);
}

void Team::tell_holder(std::uint8_t number) {
  const double now = shared_->now();
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.set_holder(number, now);
}

void Team::tell_silence(std::optional<double> until) {
  const double now = shared_->now();
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.set_silence(until, now);
  shared_->may_speak = true;
}

void Team::tell(std::string_view key, const Value& value) {
  const double now = shared_->now();
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.tell(key, value, now);
}

std::vector<team::Peer> Team::peers() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->roster.peers(shared_->now());
}

std::vector<team::Heard> Team::last_of(const team::Wanted& wanted) const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->roster.last_of(wanted);
}

std::map<std::uint8_t, team::Neighbour> Team::heard(std::string_view link) const {
  const auto found = edges_.find(link);
  if (found == edges_.end()) {
    throw std::out_of_range("no link " + std::string{link});
  }
  return found->second->heard();
}

}  // namespace poseidon
