#include "poseidon/core/team/team.hpp"

#include <algorithm>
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
constexpr std::size_t kMostFrame = 65'536;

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
  if (capacity.frame < team::kLeastFrame || capacity.frame > kMostFrame) {
    throw std::invalid_argument(std::format("carries {} bytes in a frame, not from {} to {}",
                                            capacity.frame, team::kLeastFrame, kMostFrame));
  }
  const bool timed = std::isfinite(capacity.turn_s) && capacity.turn_s > 0 &&
                     std::isfinite(capacity.air_s) && capacity.air_s >= 0;
  if (!timed) {
    throw std::invalid_argument("does not say how long its turns and its frames take");
  }
}
}  // namespace

// One link and the Core's side of it.
class Team::Edge final : public Mesh {
 public:
  Edge(std::string name, std::uint8_t number, Log log)
      : name_{std::move(name)}, number_{number}, log_{std::move(log)} {}

  void open(const LinkManifest& manifest, const Settings& settings) {
    link_ = manifest.make(*this, settings);
    if (link_ == nullptr) {
      throw std::invalid_argument("was not made by its plugin");
    }
    check(link_->capacity());
  }

  // Only that this robot is there: what a frame carries comes with the beacon (#50).
  std::vector<std::byte> next_frame() override {
    const std::scoped_lock lock{mutex_};
    return encode(team::Frame{.sender = number_, .count = ++count_, .items = {}});
  }

  void hear(std::span<const std::byte> frame) override {
    // No link of this Core or another has a frame of more than the most, so that is not read.
    const auto heard = frame.size() > kMostFrame ? std::nullopt : team::decode(frame);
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
  std::string name_;
  std::uint8_t number_;
  Log log_;
  mutable std::mutex mutex_;
  std::uint8_t count_ = 0;
  bool said_noise_ = false;  // each is said once, not for every frame
  bool said_echo_ = false;
  std::map<std::uint8_t, Neighbour> neighbours_;
  std::unique_ptr<Link> link_;  // last, so its threads end before what they call
};

Team::Team(const Registry& registry, const Settings& links, std::uint8_t number, const Log& log) {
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
      edges_.emplace(name, std::make_unique<Edge>(name, number, log))
          .first->second->open(manifest, settings);
    } catch (const std::exception& error) {
      throw std::invalid_argument(std::format("link '{}': {}", name, error.what()));
    }
  }
}
Team::~Team() = default;

std::map<std::uint8_t, Team::Neighbour> Team::heard(std::string_view link) const {
  const auto found = edges_.find(link);
  if (found == edges_.end()) {
    throw std::out_of_range("no link " + std::string{link});
  }
  return found->second->heard();
}

}  // namespace poseidon
