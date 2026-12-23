#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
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

inline constexpr std::size_t kMaxPortValues = 65600;

struct Start {
  std::uint32_t library_id;
  std::uint32_t revision;
  Tree tree;
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<msg::PortValue> arguments = {};
};
struct Edit {
  std::uint32_t library_id = 0;
  std::uint32_t revision = 0;
  Tree tree;
};
struct Stop {};
struct Handoff {
  std::string holder;
  msg::Lease lease;
};
using Command = std::variant<Start, Edit, Stop, Handoff>;

struct Taken {
  msg::ResultCode code = msg::RESULT_CODE_OK;
  std::string why;
  msg::Outcome effect = msg::OUTCOME_NO_EFFECT;
  std::uint32_t running = 0;
};

inline std::uint32_t running(const msg::Summary& now) {
  return now.state() == msg::MISSION_STATE_RUNNING ? now.library_id() : 0;
}

class Flight {
 public:
  Flight(std::uint32_t boot, const Tree& fallback);

  void set_restart_note(std::string note);
  bool resume(Engine& engine, Start wanted, const Progress& from, int restarts);
  Taken apply(Engine& engine, Command command, const std::string& principal);
  [[nodiscard]] bool changed() const { return changed_; }
  msg::ChangeEventBatch record(const std::vector<Event>& events);
  [[nodiscard]] const msg::Summary& summary() const { return summary_; }
  void show(msg::GetMissionStateReply& reply) const;

 private:
  struct Shown {
    std::string path;
    std::string type;
    bool leaf;
    msg::NodeStatus status = msg::NODE_STATUS_UNSPECIFIED;
  };
  struct Shape {
    std::string role;
    std::vector<Port> outputs;
    std::vector<Shown> nodes;
  };
  static Shape shape_of(const Tree& tree);
  Taken start(Engine& engine, Start& wanted);
  void show_started(Shape shape, Start& wanted);
  Taken edit(Engine& engine, Edit& wanted);
  static Taken stop(Engine& engine);
  [[nodiscard]] std::uint32_t flying(const Engine& engine) const;
  void note(const Event& event);
  void note(const PhaseChanged& changed);
  msg::MissionChanged& note(msg::MissionState state, msg::MissionCause cause);
  void fail(const Fault& error);
  void complete(const Outputs& outputs);

  std::array<Shape, 2> shapes_;
  Shape edited_;
  std::size_t told_ = 0;
  msg::Summary summary_;
  std::vector<msg::PortValue> outputs_;
  std::vector<msg::PortValue> arguments_;
  msg::ChangeEventBatch batch_;
  std::optional<msg::MissionError> error_;
  std::string commander_;
  std::string restart_note_;
  bool changed_ = false;
};

}  // namespace poseidon::api
