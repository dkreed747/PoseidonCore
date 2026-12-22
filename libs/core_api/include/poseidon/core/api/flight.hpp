#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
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
  std::string name;
  Tree tree;
};
// A live edit. Nothing for the tick to do if that mission has ended since.
struct Edit {
  std::uint32_t library_id;
  std::uint32_t revision;
  Tree tree;
};
struct Stop {};
// Control went to this client. The engine does not care, and the events say it in their order.
struct Handoff {
  std::string holder;
};
using Command = std::variant<Start, Edit, Stop, Handoff>;

// How the tick took a command.
struct Taken {
  msg::ResultCode code = msg::RESULT_CODE_OK;
  std::string why;  // with another code than OK
  msg::Outcome effect = msg::OUTCOME_NO_EFFECT;
  std::uint32_t running = 0;  // with BUSY: the library ID of the mission that is
};

// The library ID of the mission that runs, or 0.
inline std::uint32_t running(const msg::Summary& now) {
  return now.state() == msg::MISSION_STATE_RUNNING ? now.library_id() : 0;
}

// The mission as clients see it: applies their commands to the engine, and turns what the engine
// did into the change events and the summary. Belongs to the tick thread, and knows no network.
class Flight {
 public:
  // `fallback` is the engine's fallback tree.
  Flight(std::uint32_t boot, const Tree& fallback);

  // Applies one command of that client.
  Taken apply(Engine& engine, Command command, const std::string& client);
  // A command has changed the mission since the last tick. The commands behind it wait for the
  // tick, so that one tick's events never mix two of them.
  [[nodiscard]] bool changed() const { return changed_; }
  // Takes in one tick: its result, the events the engine's sink was given, and whether the engine
  // is still active. Returns the tick's change events, numbered.
  msg::ChangeEventBatch record(std::optional<Status> result, const std::vector<Event>& events,
                               bool active);
  // As of the last command or tick.
  [[nodiscard]] const msg::Summary& summary() const { return summary_; }
  // The summary, and the status of every node a reader of all the events so far would know.
  void show(msg::GetMissionStateReply& reply) const;
  // The name of the mission last started, empty if none was.
  [[nodiscard]] const std::string& mission() const { return name_; }

 private:
  // How the events show each node of a tree, by its index in the engine.
  struct Shown {
    std::uint32_t id;  // on the wire. Never 0, which means "no node"
    bool leaf;         // a behavior: a node without children
  };
  static std::vector<Shown> shape_of(const Tree& tree);
  Taken start(Engine& engine, Start& wanted);
  Taken edit(Engine& engine, Edit& wanted);
  Taken stop(Engine& engine);
  void note(const Event& event);
  void note(msg::MissionState state, msg::MissionCause cause);
  [[nodiscard]] const Shown& shown(std::size_t index) const;

  std::array<std::vector<Shown>, 2> shapes_;  // of the mission, of the fallback tree
  std::vector<Shown> edited_;  // of the mission once the engine reports the edit it has taken
  std::map<std::uint32_t, msg::NodeStatus> statuses_;  // by node ID, as the events told them
  msg::Summary summary_;                               // also the record of the mission's state
  msg::ChangeEventBatch batch_;                        // the events since the last tick
  std::string name_;
  std::string commander_;  // the client whose command last changed the mission
  bool changed_ = false;
};

}  // namespace poseidon::api
