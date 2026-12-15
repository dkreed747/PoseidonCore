#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/io.hpp"
#include "poseidon/node.hpp"

namespace poseidon {

// What happened in one tick, in order.
struct StatusChanged {
  std::size_t node = 0;
  std::optional<Status> status;  // empty: stopped
};
struct KeyWritten {
  std::string key;
  Value value;
};
struct Fault {
  std::optional<std::size_t> node;  // empty: the engine or platform I/O
  std::string what;
};
using Event = std::variant<StatusChanged, KeyWritten, Fault>;
// Called once at the end of every tick, on the tick thread, so it must not block.
using EventSink = std::function<void(double now, const std::vector<Event>& events)>;

// Runs one mission against the registered platform I/O. Everything but push belongs to one
// thread, the tick thread.
class Engine final : public Ingest {
 public:
  // Makes every registered Io, each with the settings filed under its name. Throws
  // std::invalid_argument on settings for a name no Io has.
  explicit Engine(const Registry& registry, EventSink sink = {},
                  const std::map<std::string, Settings, std::less<>>& io_settings = {});
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;
  Engine(Engine&&) = delete;
  Engine& operator=(Engine&&) = delete;
  ~Engine() override;

  // Telemetry from any thread. The latest sample per key is latched at the next tick, where a
  // sample for an unknown or non-telemetry key, or of the wrong type, becomes a fault.
  void push(std::string_view key, Value value) override;

  // Replaces the mission, stopping the one that is running. The tree must have been compiled
  // against this engine's registry.
  void start(Tree tree);
  void stop();

  // One cycle: latch telemetry, tick the tree, send commands, emit events. The caller owns the
  // clock and the wait between ticks. Returns the root's status, or nothing when idle. A mission
  // ends when its root stops running, and from then on commands decay to their failsafes.
  std::optional<Status> tick(double now);

 private:
  class Context;
  struct Live {
    std::unique_ptr<Node> node;
    std::optional<Status> status;
    std::uint64_t ticked = 0;  // the tick number it was last ticked in
  };

  Status tick_node(std::size_t index);
  void halt(std::size_t index, StopReason why);
  void set_status(std::size_t index, std::optional<Status> status);
  void write(std::size_t slot, const Value& value);

  Blackboard board_;
  EventSink sink_;
  std::mutex mutex_;
  std::map<std::string, Value, std::less<>> inbox_;  // guarded by mutex_
  Tree tree_;
  std::vector<Live> live_;  // parallel to tree_.nodes
  bool active_ = false;
  std::vector<Event> events_;
  std::vector<std::unique_ptr<Io>> ios_;  // last, so I/O threads stop before what they push to
};

}  // namespace poseidon
