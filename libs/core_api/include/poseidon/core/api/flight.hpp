#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/node.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {
namespace msg = triton::v1;

// What a client can ask of the tick, ready to apply: compiled trees and plain values.
struct Start {
  std::uint32_t library_id;
  std::uint32_t revision;
  Tree tree;
  // That `tree` was made with, by port.
  // NOLINTNEXTLINE(readability-redundant-member-init): lets `{.tree = ...}` leave it out
  std::vector<msg::PortValue> arguments = {};
};
// A live edit. Nothing for the tick to do if that mission has ended since.
struct Edit {
  std::uint32_t library_id;
  std::uint32_t revision;
  Tree tree;
};
struct Stop {};
// Who holds control has changed, or whether it is heard from. The engine does not care, and the
// events say it in their order.
struct Handoff {
  std::string holder;
  msg::Lease lease;
};
using Command = std::variant<Start, Edit, Stop, Handoff>;

// How the tick took a command.
struct Taken {
  msg::ResultCode code = msg::RESULT_CODE_OK;
  std::string why;  // with another code than OK
  msg::Outcome effect = msg::OUTCOME_NO_EFFECT;
  std::uint32_t running = 0;  // with BUSY: the library ID of the mission that is
};

// The library ID of the mission that ran as of that summary, or 0.
inline std::uint32_t running(const msg::Summary& now) {
  return now.state() == msg::MISSION_STATE_RUNNING ? now.library_id() : 0;
}

// The mission as clients see it: applies their commands to the engine, and turns what the engine
// did into the change events and the summary. Belongs to the tick thread, and knows no network.
class Flight {
 public:
  // `fallback` is the engine's fallback tree.
  Flight(std::uint32_t boot, const Tree& fallback);

  // What a restart of the Core interrupted and what comes of it. `show` has it until a mission
  // starts. `waits`: the fallback tree has yet to fly.
  void set_restart_note(std::string note, bool waits);
  // Applies one command of that principal.
  Taken apply(Engine& engine, Command command, const std::string& principal);
  // A command has changed the mission since the last tick. The commands behind it wait for the
  // tick, so that one tick's events never mix two of them.
  [[nodiscard]] bool changed() const { return changed_; }
  // Takes in one tick, by the events the engine's sink was given. Returns the tick's change events,
  // numbered.
  msg::ChangeEventBatch record(const std::vector<Event>& events);
  // As of the last tick.
  [[nodiscard]] const msg::Summary& summary() const { return summary_; }
  // The summary, the role of the tree that flies, and the status of every node a reader of all the
  // events so far would know.
  void show(msg::GetMissionStateReply& reply) const;

 private:
  // How the events show each node of a tree, by its index in the engine.
  struct Shown {
    std::string path;
    bool leaf;                                              // a behavior: a node without children
    msg::NodeStatus status = msg::NODE_STATUS_UNSPECIFIED;  // as the events told it, if they did
  };
  struct Shape {
    std::string role;
    std::vector<Shown> nodes;
  };
  static Shape shape_of(const Tree& tree);
  Taken start(Engine& engine, Start& wanted);
  Taken edit(Engine& engine, Edit& wanted);
  Taken stop(Engine& engine);
  // The library ID of the mission that flies, or 0.
  [[nodiscard]] std::uint32_t flying(const Engine& engine) const;
  void note(const Event& event);
  void note(const PhaseChanged& changed);
  void note(msg::MissionState state, msg::MissionCause cause);

  std::array<Shape, 2> shapes_;  // of the mission, of the fallback tree
  Shape edited_;                 // of the mission once the engine reports the edit it has taken
  std::size_t told_ = 0;         // which of shapes_ the events are of
  msg::Summary summary_;
  std::vector<msg::PortValue> arguments_;  // of the mission in summary_
  msg::ChangeEventBatch batch_;            // the events since the last tick
  std::string commander_;                  // the principal whose command last changed the mission
  std::string restart_note_;               // empty once a mission has started
  bool waits_ = false;  // the fallback tree flies later, unless a stop comes first
  bool changed_ = false;
};

}  // namespace poseidon::api
