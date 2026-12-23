#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/io.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

struct ReplayedKey {
  Key key;
  Slot::Role role = Slot::Role::Private;
  std::shared_ptr<const Value> last;
  double written = 0;
  [[nodiscard]] const Value* read(double now) const {
    return last && now - written <= key.max_age_s ? last.get() : nullptr;
  }
};

class Replay {
 public:
  using Keys = std::map<std::string, ReplayedKey, std::less<>>;

  explicit Replay(const Registry& registry);
  void apply(const Event& event);
  [[nodiscard]] const Keys& keys() const { return keys_; }
  [[nodiscard]] const std::shared_ptr<const Tree>& tree() const { return tree_; }
  [[nodiscard]] const std::vector<std::optional<Status>>& status_by_node() const {
    return status_by_node_;
  }

 private:
  void take_over(std::shared_ptr<const Tree> tree);
  void edit(std::shared_ptr<const Tree> tree);
  void follow_peers_of(const Tree& tree);

  Keys keys_;
  std::shared_ptr<const Tree> tree_;
  std::vector<std::optional<Status>> status_by_node_;
};

struct FailureRecord {
  struct Tick {
    double now = 0;
    std::vector<Event> events;
    std::size_t bytes = 0;
  };
  Replay before_first_tick;
  std::deque<Tick> ticks;
};

class FailureRecorder {
 public:
  static constexpr std::size_t kMostTicks = 600;
  static constexpr std::size_t kMostBytes = 32UL * 1024 * 1024;

  explicit FailureRecorder(const Registry& registry, std::size_t most_bytes = kMostBytes)
      : most_bytes_{most_bytes}, before_first_tick_{registry} {}
  void record(double now, const std::vector<Event>& events);
  [[nodiscard]] const std::shared_ptr<const FailureRecord>& last_failure() const {
    return last_failure_;
  }

 private:
  void keep(FailureRecord::Tick tick);
  void freeze();
  void forget_oldest();
  void forget_all();

  std::size_t most_bytes_;
  bool mission_flies_ = false;
  Replay before_first_tick_;
  std::deque<FailureRecord::Tick> ticks_;
  std::size_t bytes_ = 0;
  std::shared_ptr<const FailureRecord> last_failure_;
};

}  // namespace poseidon
