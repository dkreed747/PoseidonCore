#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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
  std::shared_ptr<const Value> value;  // never null, and never changed after
};
struct Fault {
  std::optional<std::size_t> node;  // empty: the engine or platform I/O
  std::string what;
};
// A tree took over the tick. Node ids in later events are its own.
struct Started {
  bool fallback = false;  // the fallback tree, because the mission failed
};
// The running mission took an edit. Node indexes in later events are the edited tree's.
struct Edited {};
using Event = std::variant<StatusChanged, KeyWritten, Fault, Started, Edited>;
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

  // Starts a mission. The start policy: while another mission is running the start is refused
  // (false), unless `replace` says to stop that one first. The fallback tree never blocks a
  // start. The tree must have been compiled against this engine's registry.
  // start and edit make the tree's nodes first. If one cannot be made (its constructor throws,
  // or a manifest written by hand is not its class) they throw, and nothing has changed.
  bool start(Tree tree, bool replace = false);
  // A live edit: the running mission goes on as `tree`, from the next tick. A node keeps its
  // state when its id (not 0), type and port bindings are unchanged, and so are its children up
  // to the last one it ever ticked, so a child can come or go behind the running one. Every
  // other node is new: if it was running, it and all below it are stopped with the reason Edited.
  // False, and nothing changes, unless a mission is running and `tree` declares the same keys.
  bool edit(Tree tree);
  // The operator's stop: ends whatever is running and goes idle. No fallback follows.
  void stop();
  // The tree kept ready to take over, one tick later, when a mission fails. It does not follow a
  // success or a stop, and nothing follows it. An empty tree: none.
  void set_fallback(Tree tree) { fallback_ = std::move(tree); }
  // Starts the fallback tree with no mission before it, as after a restart of the Core. False,
  // and nothing changes, if there is none or something is running.
  bool fall_back();
  // The longest a mission may run, in seconds, before it is stopped and has failed. The fallback
  // tree has no limit.
  void set_time_limit(double seconds) { time_limit_ = seconds; }
  // Reports a problem of the caller's own, such as a tick that ran late, with the next tick's
  // events. It fails nothing.
  void fault(std::string what) { events_.emplace_back(Fault{.node = {}, .what = std::move(what)}); }
  // A mission or the fallback tree will be ticked next.
  [[nodiscard]] bool active() const { return active_; }

  // One cycle: latch telemetry, tick the tree, send commands, emit events. The caller owns the
  // clock and the wait between ticks. Returns the status of the root it ticked, or nothing when
  // idle. A mission ends when its root stops running. If it failed, the fallback tree is ticked
  // from the next tick. Otherwise the engine is idle and commands decay to their failsafes.
  std::optional<Status> tick(double now);

 private:
  class Context;
  struct Live {
    std::unique_ptr<Node> node;
    std::optional<Status> status;
    // The tick number it was last ticked in. A node an edit made new keeps it from the node that
    // had its id.
    std::uint64_t ticked = 0;
  };

  static std::vector<Live> make(const Tree& tree);
  void load(Tree tree, std::vector<Live> live, bool fallback);
  [[nodiscard]] bool survives(std::size_t index, const Tree& tree, std::size_t place) const;
  Status tick_node(std::size_t index);
  void halt(std::size_t index, StopReason why);
  void set_status(std::size_t index, std::optional<Status> status);
  void write(std::size_t slot, Value value);

  Blackboard board_;
  EventSink sink_;
  std::mutex mutex_;
  std::map<std::string, Value, std::less<>> inbox_;  // guarded by mutex_
  Tree tree_;
  std::vector<Live> live_;  // parallel to tree_.nodes
  bool active_ = false;
  bool recovering_ = false;  // tree_ is the fallback
  Tree fallback_;
  double time_limit_ = std::numeric_limits<double>::infinity();
  std::optional<double> started_;  // the time of the running tree's first tick
  std::vector<Event> events_;
  std::vector<std::unique_ptr<Io>> ios_;  // last, so I/O threads stop before what they push to
};

}  // namespace poseidon
