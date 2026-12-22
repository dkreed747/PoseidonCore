#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/io.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

// One typed, declared key. Nothing is created at runtime.
struct Slot {
  enum class Role : std::uint8_t { Private, Telemetry, Command };
  Key key;
  Role role = Role::Private;
  std::optional<Stored> failsafe;       // the key's, in the key's type
  std::shared_ptr<const Stored> value;  // null: never written. Its events share it
  double written = 0;                   // the time of the last write
  std::uint64_t tick = 0;               // the tick number of the last write
  std::optional<Id> source;             // the participant the value came from. None: this one
};

// The world scope, fixed by the registered platform I/O, followed by one mission's private scope.
// Only the tick thread touches it. Outputs see it read-only, as the Commands of this tick.
class Blackboard final : public Commands {
 public:
  // Throws std::invalid_argument when two I/O manifests declare the same key.
  explicit Blackboard(const Registry& registry);
  // Replaces the private scope with these keys, all unset. False if a name is already a world key.
  bool open(const std::map<std::string, Type, std::less<>>& keys);

  [[nodiscard]] std::optional<std::size_t> find(std::string_view name) const;
  [[nodiscard]] const Slot& slot(std::size_t index) const { return slots_.at(index); }

  // The one read rule: the value while it is younger than the key's max age, then the failsafe,
  // then null. So stale telemetry reads as unset and an unwritten command decays to its failsafe.
  // The age and tick are the last write's, but for a failsafe, which nobody wrote.
  [[nodiscard]] Reading read(std::size_t index) const;
  [[nodiscard]] const Value* get(std::string_view key) const override;
  // Throws std::runtime_error on a value of the wrong type, and on a second write to a command
  // key in one tick. What it replaces is kept until the next tick, as a node may still read it.
  // `source` is the participant the value came from, none for this one.
  std::shared_ptr<const Stored> write(std::size_t index, Value value,
                                      std::optional<Id> source = std::nullopt);

  // The clock every read and write uses. A tick starts by advancing it.
  // It takes back what the last tick lent, so a reference into a key's value is good for one tick.
  void advance(double now);
  [[nodiscard]] double now() const override { return now_; }
  [[nodiscard]] std::uint64_t tick() const { return tick_; }

 private:
  std::vector<Slot> slots_;
  std::vector<std::shared_ptr<const Stored>> replaced_;  // in this tick
  std::map<std::string, std::size_t, std::less<>> index_;
  double now_ = 0;
  std::uint64_t tick_ = 1;  // so that no write is in tick 0, not even one before the first tick
};

}  // namespace poseidon
