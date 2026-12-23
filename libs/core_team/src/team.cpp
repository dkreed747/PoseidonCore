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
// The `type` of an entry, taken out of its settings.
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

// One link and the Core's side of it.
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
    const std::size_t room = link == nullptr ? 0 : link->capacity().frame;
    const std::scoped_lock lock{mutex_, shared_->mutex};
    team::Frame frame{.sender = number_, .count = ++count_, .items = {}};
    if (room != 0) {
      frame.items = shared_->roster.next_items(Shared::now(), turn_, room);
    }
    return encode(frame);
  }

  void hear(std::span<const std::byte> frame) override {
    // No link of this Core or another has a frame of more than the most, so that is not read.
    const auto heard = frame.size() > team::kMostFrame ? std::nullopt : team::decode(frame);
    const Link* link = made_;
    const double air_s = link == nullptr ? 0 : link->capacity().air_s;
    const std::scoped_lock lock{mutex_};
    if (!heard) {
      if (!std::exchange(said_noise_, true)) {
        log_(std::format("link {}: got {} bytes that are no frame of this version", name_,
                         frame.size()));
      }
      return;
    }
    if (heard->sender == number_) {
      if (!std::exchange(said_echo_, true)) {
        log_(std::format("link {}: hears itself, or another robot with its number {}", name_,
                         number_));
      }
      return;
    }
    if (link != nullptr) {
      const double sent = Shared::now() - std::max(0.0, air_s);
      const std::scoped_lock both{shared_->mutex};
      shared_->roster.hear(*heard, sent);
    }
    const auto [found, first] =
        neighbours_.try_emplace(heard->sender, Neighbour{.count = heard->count, .loss = 0});
    if (first) {
      log_(std::format("link {}: hears robot {}", name_, heard->sender));
      return;
    }
    Neighbour& from = found->second;
    // The shorter way round, as the count turns over.
    const auto gap = static_cast<std::int8_t>(heard->count - from.count);
    constexpr int kMostLate = 16;
    if (gap <= 0 && gap >= -kMostLate) {  // the same frame again, or one that comes late
      return;
    }
    // Each frame counts for a tenth: one that was missed as lost, then this one as not. A robot
    // that was away is not known to have lost more than a few, and one that began again, further
    // back than a frame is late, none.
    constexpr double kShare = 0.1;
    constexpr int kMostMissed = 20;
    for (int missed = std::min(gap - 1, kMostMissed); missed > 0; --missed) {
      from.loss += kShare * (1 - from.loss);
    }
    from.loss -= kShare * from.loss;
    from.count = heard->count;
  }

  [[nodiscard]] std::map<std::uint8_t, Neighbour> heard() const {
    const std::scoped_lock lock{mutex_};
    return neighbours_;
  }

 private:
  Shared* shared_;
  std::string name_;
  std::uint8_t number_;
  Log log_;
  mutable std::mutex mutex_;
  std::uint8_t count_ = 0;
  team::Turn turn_;
  bool said_noise_ = false;  // each is said once, not for every frame
  bool said_echo_ = false;
  std::map<std::uint8_t, Neighbour> neighbours_;
  std::atomic<const Link*> made_{nullptr};
  std::unique_ptr<Link> link_;  // last, so its threads end before what they call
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

std::map<std::uint8_t, Team::Neighbour> Team::heard(std::string_view link) const {
  const auto found = edges_.find(link);
  if (found == edges_.end()) {
    throw std::out_of_range("no link " + std::string{link});
  }
  return found->second->heard();
}

}  // namespace poseidon
