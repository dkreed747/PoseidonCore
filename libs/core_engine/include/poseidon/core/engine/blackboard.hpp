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

// A value as it was written, never changed after. The slot, the events and later the wire share
// it. Its conversions live as long as it does, and only the tick thread touches them.
struct Stored {
  Value value;
  mutable Conversions conversions;
};

// One typed, declared key. Nothing is created at runtime.
struct Slot {
  enum class Role : std::uint8_t { Private, Telemetry, Command };
  Key key;
  Role role = Role::Private;
  std::shared_ptr<const Stored> value;
  double written = 0;      // the time of the last write
  std::uint64_t tick = 0;  // the tick number of the last write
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
  [[nodiscard]] const Value* read(std::size_t index) const;
  [[nodiscard]] const Value* get(std::string_view key) const override;
  // Throws std::runtime_error on a value of the wrong type, and on a second write to a command
  // key in one tick.
  std::shared_ptr<const Stored> write(std::size_t index, Value value);
  [[nodiscard]] Conversions* conversions(std::size_t index) const {
    const Slot& slot = slots_.at(index);
    return slot.value && now_ - slot.written <= slot.key.max_age_s ? &slot.value->conversions
                                                                   : nullptr;
  }

  // The clock every read and write uses. A tick starts by advancing it.
  void advance(double now) {
    now_ = now;
    retired_.clear();
    ++tick_;
  }
  [[nodiscard]] double now() const override { return now_; }
  [[nodiscard]] std::uint64_t tick() const { return tick_; }

 private:
  std::vector<Slot> slots_;
  // Overwritten this tick. A node may still hold a reference into one.
  std::vector<std::shared_ptr<const Stored>> retired_;
  std::map<std::string, std::size_t, std::less<>> index_;
  double now_ = 0;
  std::uint64_t tick_ = 0;
};

}  // namespace poseidon
