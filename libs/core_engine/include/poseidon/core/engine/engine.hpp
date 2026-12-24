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

enum class Phase : std::uint8_t {
  Idle,
  Mission,
  Recovery,
};
enum class Cause : std::uint8_t { Command, Completed, Failed, Restart };
struct Mission {
  Phase phase = Phase::Idle;
  std::string name;
  int restarts = 0;
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string hash = {};
  bool wants_fallback = true;
  std::shared_ptr<const Edits> edits = nullptr;
  bool operator==(const Mission&) const = default;
};

struct StatusChanged {
  std::size_t node = 0;
  std::optional<Status> status;
};
struct KeyWritten {
  std::string key;
  std::shared_ptr<const Stored> value;
  double written = 0;
};
struct KeyCleared {
  std::string key;
};
struct Fault {
  std::optional<std::size_t> node;
  std::string what;
};
struct PhaseChanged {
  Phase from = Phase::Idle;
  Phase to = Phase::Idle;
  Cause cause = Cause::Command;
  std::shared_ptr<const Tree> took_over;
  std::optional<Fault> error;
  Outputs outputs;
};
struct Edited {
  std::shared_ptr<const Tree> tree;
};
struct Visited {
  std::vector<bool> by_node;
};
using Event =
    std::variant<StatusChanged, KeyWritten, KeyCleared, Fault, PhaseChanged, Edited, Visited>;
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

struct Progress {
  struct Node {
    std::optional<Status> result;
    List states;
    bool operator==(const Node&) const = default;
  };
  Arguments arguments;
  std::map<std::string, Value, std::less<>> keys;
  std::vector<Node> nodes;
  bool operator==(const Progress&) const = default;
};

class Engine final {
 public:
  explicit Engine(const Registry& registry, EventSink sink = {},
                  const std::map<std::string, Settings, std::less<>>& io_settings = {});
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;
  Engine(Engine&&) = delete;
  Engine& operator=(Engine&&) = delete;
  ~Engine();

  bool start(Tree tree, bool replace = false);
  bool resume(Tree tree, const Progress& from, int restarts);
  Progress progress();
  bool edit(Tree tree);
  void stop();
  void set_fallback(Tree tree);
  bool fall_back(Mission interrupted, std::string why);
  std::vector<std::string> required_telemetry_without_value(const Tree& tree);
  [[nodiscard]] std::vector<std::string> telemetry_waited_for() {
    return wants_telemetry_ ? required_telemetry_without_value(*tree_) : std::vector<std::string>{};
  }
  [[nodiscard]] bool waits_for_telemetry() const { return wants_telemetry_; }
  static constexpr double kLongestWaitForTelemetry = 10;
  void set_time_limit(double seconds) { time_limit_ = seconds; }
  void set_peers(LastOfEachPeer peers) { peers_ = std::move(peers); }
  void set_team(EveryPeer team) { team_ = std::move(team); }
  void fault(std::string what) { events_.emplace_back(Fault{.node = {}, .what = std::move(what)}); }
  [[nodiscard]] const Mission& mission() const { return mission_; }
  [[nodiscard]] std::string role() const {
    return mission_.phase == Phase::Mission ? tree_->role : "";
  }
  [[nodiscard]] std::set<std::string> keys_read_of_peers() const;
  [[nodiscard]] std::optional<double> silent_until() const;
  [[nodiscard]] bool active() const { return mission_.phase != Phase::Idle; }

  [[nodiscard]] std::vector<Latest> world_in_order_of_declared_keys() const {
    return board_.world_in_order_of_declared_keys();
  }

  std::optional<Status> tick(double now);

 private:
  class Context;
  class Inlet;
  struct Live {
    std::unique_ptr<Node> node;
    std::optional<Status> status = std::nullopt;
    std::optional<Status> result = std::nullopt;
    std::uint64_t ticked = 0;
    bool begun = false;
    bool unsaved = false;
    bool broke = false;
  };

  struct Held {
    std::size_t slot = 0;
    std::size_t node = 0;
    double written = 0;
    std::uint64_t tick = 0;
  };

  void send();
  static Live make(const Tree::Node& node);
  static std::vector<Live> make(const Tree& tree);
  static void restore(const Tree& tree, std::vector<Live>& live, const Progress& from);
  static std::vector<Live> make_fallback(const Tree& tree);
  void begin(Tree tree, std::vector<Live> live, int restarts, Cause why);
  [[nodiscard]] bool hold_for_telemetry(double now);
  [[nodiscard]] std::set<std::string> required_and_unset(const Tree& tree);
  void load(Tree tree, std::vector<Live> live, Mission next, Cause why,
            std::optional<Fault> error = {});
  void enter(Mission next, Cause why, std::optional<Fault> error = {}, Outputs outputs = {});
  [[nodiscard]] Outputs outputs() const;
  [[nodiscard]] Fault blame(std::size_t before) const;
  Status tick_mission(double now);
  void forget(std::size_t index);
  Status tick_root();
  Status tick_node(std::size_t index);
  void halt(std::size_t index, StopReason why);
  void set_status(std::size_t index, std::optional<Status> status);
  void claim(std::size_t slot, std::size_t node);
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
  Inbox inbox_;
  struct Followed {
    Slot slot;
    std::uint64_t arrival = 0;
  };
  LastOfEachPeer peers_;
  EveryPeer team_ = [] { return std::vector<team::Peer>{}; };
  std::map<PeerKey, Followed> followed_;
  std::optional<Fault> missed_;
  std::shared_ptr<const Tree> tree_ = std::make_shared<const Tree>();
  std::vector<Live> live_;
  std::vector<Held> held_;
  Mission mission_;
  Progress left_;
  Tree fallback_;
  std::vector<Live> ready_;
  double time_limit_ = std::numeric_limits<double>::infinity();
  std::optional<double> started_;
  bool wants_telemetry_ = false;
  std::optional<double> waits_until_;
  std::set<std::string> unsaved_keys_;
  std::vector<Event> events_;
  std::vector<std::unique_ptr<Ingest>> inlets_;
  std::vector<std::unique_ptr<Io>> ios_;
};

}  // namespace poseidon
