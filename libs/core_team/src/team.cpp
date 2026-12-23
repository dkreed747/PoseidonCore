#include "poseidon/core/team/team.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <mutex>
#include <optional>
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
  Shared(const Registry& registry, team::Self self, const Log& log)
      : roster{registry, std::move(self), log} {}
  [[nodiscard]] static double now() {
    return std::chrono::duration<double>{std::chrono::steady_clock::now().time_since_epoch()}
        .count();
  }
  std::mutex mutex;
  team::Roster roster;
};

class Team::Edge final : public Mesh {
 public:
  Edge(Shared& shared, std::string name, std::uint8_t number, Log log)
      : shared_{&shared}, name_{std::move(name)}, number_{number}, log_{std::move(log)} {}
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
    check(link_->capacity());
    made_ = link_.get();
  }

  std::vector<std::byte> next_frame() override {
    const Link* link = made_;
    const Capacity can = link == nullptr ? Capacity{} : link->capacity();
    const double now = Shared::now();
    const std::scoped_lock lock{mutex_, shared_->mutex};
    team::Frame frame{.sender = number_, .count = ++count_, .items = {}};
    if (link != nullptr) {
      drop_lost(now, can);
      frame.items = shared_->roster.next_items(now, turn_, can.frame);
    }
    return encode(frame);
  }

  void hear(std::span<const std::byte> bytes) override {
    const Link* link = made_;
    if (link == nullptr) {
      return;
    }
    const Capacity can = link->capacity();
    const auto frame = bytes.size() > team::kMostFrame ? std::nullopt : team::decode(bytes);
    const double now = Shared::now();
    const std::scoped_lock lock{mutex_};
    if (!frame) {
      say_once(said_noise_,
               std::format("got {} bytes that are no frame of this version", bytes.size()));
    } else if (frame->sender == number_) {
      say_once(said_echo_,
               std::format("hears itself, or another robot with its number {}", number_));
    } else if (meet(*frame, now, can)) {
      const std::scoped_lock both{shared_->mutex};
      shared_->roster.hear(*frame, now - std::max(0.0, can.air_s));
    }
  }

  [[nodiscard]] std::map<std::uint8_t, team::Neighbour> heard() const {
    const std::scoped_lock lock{mutex_};
    return neighbours_;
  }

 private:
  void say(const std::string& what) { log_(std::format("link {}: {}", name_, what)); }
  void say_once(bool& said, const std::string& what) {
    if (!std::exchange(said, true)) {
      say(what);
    }
  }

  void drop_lost(double now, const Capacity& can) {
    std::erase_if(neighbours_, [&](const auto& each) {
      const bool is_lost = each.second.is_lost(now, can);
      if (is_lost) {
        say(std::format("no longer hears robot {}", each.first));
      }
      return is_lost;
    });
  }

  bool meet(const team::Frame& frame, double now, const Capacity& can) {
    drop_lost(now, can);
    const auto [found, first] = neighbours_.try_emplace(frame.sender);
    if (first) {
      say(std::format("hears robot {}", frame.sender));
    }
    const bool is_heard = found->second.hear(now, can, frame.count);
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
  std::uint8_t number_;
  Log log_;
  mutable std::mutex mutex_;
  std::uint8_t count_ = 0;
  team::Turn turn_;
  bool said_noise_ = false;
  bool said_echo_ = false;
  bool said_flood_ = false;
  std::map<std::uint8_t, team::Neighbour> neighbours_;
  std::atomic<const Link*> made_{nullptr};
  std::unique_ptr<Link> link_;
};

Team::Team(const Registry& registry, const Settings& links, const team::Self& self, const Log& log)
    : shared_{std::make_unique<Shared>(registry, self, log)} {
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
      edges_.emplace(name, std::make_unique<Edge>(*shared_, name, self.number, log))
          .first->second->open(manifest, settings);
    } catch (const std::exception& error) {
      throw std::invalid_argument(std::format("link '{}': {}", name, error.what()));
    }
  }
}
Team::~Team() = default;

void Team::tell_role(const std::string& role) {
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.set_role(role);
}

void Team::tell(std::string_view key, const Value& value) {
  const double now = Shared::now();
  const std::scoped_lock lock{shared_->mutex};
  shared_->roster.tell(key, value, now);
}

std::vector<team::Heard> Team::last_of(const team::Wanted& wanted) const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->roster.last_of(wanted, Shared::now());
}

std::map<std::uint8_t, team::Neighbour> Team::heard(std::string_view link) const {
  const auto found = edges_.find(link);
  if (found == edges_.end()) {
    throw std::out_of_range("no link " + std::string{link});
  }
  return found->second->heard();
}

}  // namespace poseidon
