#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/io.hpp"
#include "poseidon/node.hpp"
#include "poseidon/team.hpp"

namespace poseidon {

// What flies, ADR 0007.
enum class Phase : std::uint8_t {
  Idle,  // nothing, so nobody commands
  Mission,
  Recovery,  // the fallback tree, for a mission that failed or that a restart interrupted
};
// Why the phase changed.
enum class Cause : std::uint8_t { Command, Completed, Failed, Restart };
// The mission as it stands. The engine is its one owner: whoever needs to know asks it.
struct Mission {
  Phase phase = Phase::Idle;
  std::string name;  // of the mission that flies, or whose fallback does. Idle: empty
  int restarts = 0;  // how many starts of the Core in a row have found it interrupted
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string hash = {};
  bool wants_fallback = true;
  bool operator==(const Mission&) const = default;
};

// What happened in one tick, in order.
struct StatusChanged {
  std::size_t node = 0;
  std::optional<Status> status;  // empty: stopped
};
struct KeyWritten {
  std::string key;
  std::shared_ptr<const Stored> value;  // never null, and never changed after
  double written = 0;
};
struct KeyCleared {
  std::string key;
};
struct Fault {
  std::optional<std::size_t> node;  // empty: the engine or platform I/O
  std::string what;
};
// The mission's phase changed. Unless it is now Idle a tree took over the tick, and node indexes in
// later events are its own.
struct PhaseChanged {
  Phase from = Phase::Idle;
  Phase to = Phase::Idle;
  Cause cause = Cause::Command;
  std::shared_ptr<const Tree> took_over;
};
// The running mission took an edit. Node indexes in later events are the edited tree's.
struct Edited {
  std::shared_ptr<const Tree> tree;
};
struct Visited {
  std::vector<bool> by_node;
};
using Event =
    std::variant<StatusChanged, KeyWritten, KeyCleared, Fault, PhaseChanged, Edited, Visited>;
// Called once at the end of every tick, on the tick thread, so it must not block.
using EventSink = std::function<void(double now, const std::vector<Event>& events)>;

struct PeerValue {
  Id source;
  std::uint64_t arrival = 0;
  std::shared_ptr<const Stored> value;
  double written = 0;
};
using LastOfEachPeer = std::function<std::vector<PeerValue>(const PeerKey&)>;
using EveryPeer = std::function<std::vector<team::Peer>()>;

inline constexpr std::string_view kTeamIo = "team";
inline constexpr std::string_view kPeers = "team.peers";
void add_team(Registry& registry);

// How far a mission has come, in values that can be written to disk: what start needs to fly on
// from there with new node objects, in this Core or after a restart.
struct Progress {
  struct Node {
    std::optional<Status> result;  // how it ended, if its parent counts on that
    List states;                   // its State members
    bool operator==(const Node&) const = default;
  };
  std::map<std::string, Value, std::less<>> keys;  // the mission's own that have a value
  std::vector<Node> nodes;                         // parallel to the tree's. Empty: the beginning
  bool operator==(const Progress&) const = default;
};

// Runs one mission against the registered platform I/O. All of it belongs to one thread, the tick
// thread. Only the Ingest that each Io is made with may be used from any other.
class Engine final {
 public:
  // Makes every registered Io, each with the settings filed under its name. Throws
  // std::invalid_argument on settings for a name no Io has.
  explicit Engine(const Registry& registry, EventSink sink = {},
                  const std::map<std::string, Settings, std::less<>>& io_settings = {});
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;
  Engine(Engine&&) = delete;
  Engine& operator=(Engine&&) = delete;
  // Stops what is running and sends once more, so the last thing every Io hears is that nobody
  // commands.
  ~Engine();

  // Starts a mission. The start policy: while another mission is running the start is refused
  // (false), unless `replace` says to stop that one first. The fallback tree never blocks a
  // start. The tree must have been compiled against this engine's registry. An empty one is
  // refused. start and edit make the tree's nodes first, and start those of the fallback tree too
  // if the mission wants one, so that a handover has nothing left that can fail. If one cannot be
  // made (its constructor throws, or a manifest written by hand is not its class) they throw, and
  // nothing has changed. `from` is where the mission picks up: what has finished stays finished and
  // what had not starts again, each node with its State as saved. Throws std::invalid_argument, and
  // nothing has changed, if it is the progress of another tree.
  bool start(Tree tree, bool replace = false, const Progress& from = {});
  // How far the running mission has come, or how far the last one had when it failed. Empty after
  // a success or a stop, and while there was no mission. A node whose State cannot be saved is a
  // fault, and picks up from the State's initial values.
  Progress progress();
  // A live edit: the running mission goes on as `tree`, from the next tick. A node whose path and
  // type are in both trees goes on, with its State, its result and its running children. If it
  // is a running action whose ports changed, it is stopped with the reason Edited and starts again
  // with the State it had. A node that is gone is stopped the same way, with all below it. An edit
  // does not move a node to another parent: it is removed, and another is inserted with a new id.
  // False, and nothing changes, unless a mission is running and `tree` declares the same keys
  // and wants a fallback tree if that one did.
  bool edit(Tree tree);
  // The operator's stop: ends whatever is running, releases every command and goes idle. No
  // fallback follows.
  void stop();
  // The tree kept ready to take over, in the same tick, when a mission that wants one fails. It
  // does not follow a success or a stop, and nothing follows it. An empty tree: none. While a
  // mission runs its nodes are made here, and it throws as start does.
  void set_fallback(Tree tree);
  bool fall_back(Mission interrupted);
  std::vector<std::string> required_telemetry_without_value(const Tree& tree);
  // The longest a mission may run, in seconds, before it is stopped and has failed. The fallback
  // tree has no limit.
  void set_time_limit(double seconds) { time_limit_ = seconds; }
  void set_peers(LastOfEachPeer peers) { peers_ = std::move(peers); }
  void set_team(EveryPeer team) { team_ = std::move(team); }
  // Reports a problem of the caller's own, such as a tick that ran late, with the next tick's
  // events. It fails nothing.
  void fault(std::string what) { events_.emplace_back(Fault{.node = {}, .what = std::move(what)}); }
  // What the next tick will tick, and for which mission.
  [[nodiscard]] const Mission& mission() const { return mission_; }
  [[nodiscard]] std::string role() const {
    return mission_.phase == Phase::Mission ? tree_->role : "";
  }
  // A mission or the fallback tree will be ticked next.
  [[nodiscard]] bool active() const { return mission_.phase != Phase::Idle; }

  // One cycle: latch telemetry, tick the tree, send commands, emit events. The caller owns the
  // clock and the wait between ticks. Returns the status of the root it ticked first, or nothing
  // when idle. A mission ends when its root stops running. If it failed and wants a fallback tree,
  // its commands are released and that tree has its first tick before the send. Otherwise the
  // engine is idle, and the next send finds nothing commanded.
  std::optional<Status> tick(double now);

 private:
  class Context;
  class Inlet;
  struct Live {
    std::unique_ptr<Node> node;
    std::optional<Status> status = std::nullopt;  // as the last event told
    std::optional<Status> result = std::nullopt;  // how it ended in its parent's present run
    std::uint64_t ticked = 0;                     // the tick number it was last ticked in
    bool begun = false;  // it, or a node below it, may hold progress that forget would clear
  };

  // A command key that a node has written in its present run.
  struct Held {
    std::size_t slot = 0;
    std::size_t node = 0;
    double written = 0;  // by this node: the time and the tick number
    std::uint64_t tick = 0;
  };

  void send();  // to every Io. A throw is a fault, and the others still have theirs
  static Live make(const Tree::Node& node);
  static std::vector<Live> make(const Tree& tree);
  static void restore(const Tree& tree, std::vector<Live>& live, const Progress& from);
  static std::vector<Live> make_fallback(const Tree& tree);
  void load(Tree tree, std::vector<Live> live, Mission next, Cause why);
  void enter(Mission next, Cause why);
  void forget(std::size_t index);
  Status tick_root();
  Status tick_node(std::size_t index);
  void halt(std::size_t index, StopReason why);
  void set_status(std::size_t index, std::optional<Status> status);
  // A node is about to write a command key. Throws std::runtime_error if it has written it in this
  // tick, or if another node has the key and runs together with this one.
  void claim(std::size_t slot, std::size_t node);
  // The lowest node that has both in or below it.
  [[nodiscard]] std::size_t common(std::size_t one, std::size_t other) const;
  void write(std::size_t slot, Value value);
  void clear(std::size_t slot);
  void clear_commands();
  void follow_peers();
  void hear_peers();

  Blackboard board_;
  EventSink sink_;
  std::mutex mutex_;
  struct Inbox {
    std::map<std::string, Value, std::less<>> samples;
    std::set<std::string> refused;
  };
  Inbox inbox_;  // guarded by mutex_
  struct Followed {
    Slot slot;
    std::uint64_t arrival = 0;
  };
  LastOfEachPeer peers_;
  EveryPeer team_ = [] { return std::vector<team::Peer>{}; };
  std::map<PeerKey, Followed> followed_;
  std::optional<Fault> missed_;
  std::shared_ptr<const Tree> tree_ = std::make_shared<const Tree>();
  std::vector<Live> live_;  // parallel to tree_->nodes
  // By nodes that run, or have ended in this tick. Two may hold one key: a branch that came first
  // took it, and the node that had it may yet run on.
  std::vector<Held> held_;
  Mission mission_;
  Progress left_;  // of the last mission, if it failed
  Tree fallback_;
  std::vector<Live> ready_;  // the fallback tree's nodes, while a mission that wants it flies
  double time_limit_ = std::numeric_limits<double>::infinity();
  std::optional<double> started_;  // the time of the running tree's first tick
  std::vector<Event> events_;
  std::vector<std::unique_ptr<Ingest>> inlets_;
  std::vector<std::unique_ptr<Io>> ios_;  // last, so I/O threads stop before what they push to
};

}  // namespace poseidon
