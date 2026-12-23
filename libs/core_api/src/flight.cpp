#include "poseidon/core/api/flight.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <string>
#include <utility>

namespace poseidon::api {

Flight::Flight(std::uint32_t boot, const Tree& fallback) : shapes_{Shape{}, shape_of(fallback)} {
  summary_.set_boot(boot);
  summary_.set_state(msg::MISSION_STATE_IDLE);
  summary_.set_lease(msg::LEASE_UNHELD);
  batch_.set_boot(boot);
}

Flight::Shape Flight::shape_of(const Tree& tree) {
  Shape shape{.role = tree.role, .nodes = {}};
  shape.nodes.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    shape.nodes.push_back({.path = node.path, .leaf = node.children.empty()});
  }
  return shape;
}

// Protobuf's reader refuses a whole reply for one string that is not UTF-8, and a damaged record or
// what a plugin throws may be anything.
void Flight::set_restart_note(std::string note, bool waits) {
  std::ranges::replace_if(note, [](unsigned char byte) { return byte >= 0x80; }, '?');
  restart_note_ = std::move(note);
  waits_ = waits;
}

Taken Flight::apply(Engine& engine, Command command, const std::string& principal) {
  Taken taken;
  if (const auto* handoff = std::get_if<Handoff>(&command)) {
    msg::ControlChanged& changed = *batch_.add_events()->mutable_control();
    changed.set_holder(handoff->holder);
    changed.set_lease(handoff->lease);
    changed.set_principal(principal);
    summary_.set_holder(handoff->holder);
    summary_.set_lease(handoff->lease);
  } else if (auto* wanted = std::get_if<Start>(&command)) {
    taken = start(engine, *wanted);
  } else if (auto* wanted = std::get_if<Edit>(&command)) {
    taken = edit(engine, *wanted);
  } else {
    taken = stop(engine);
  }
  if (taken.effect == msg::OUTCOME_APPLIED) {
    changed_ = true;
    commander_ = principal;
  }
  return taken;
}

std::uint32_t Flight::flying(const Engine& engine) const {
  return engine.mission().phase == Phase::Mission ? summary_.library_id() : 0;
}

// The start policy is to refuse while another mission runs. The fallback tree is no mission.
Taken Flight::start(Engine& engine, Start& wanted) {
  const std::uint32_t now = flying(engine);
  if (now == wanted.library_id) {
    const auto text = [](const msg::PortValue& argument) { return argument.SerializeAsString(); };
    if (std::ranges::equal(arguments_, wanted.arguments, {}, text, text)) {
      return {};
    }
    return {.code = msg::RESULT_CODE_BUSY,
            .why = "it is running with other arguments: stop it first",
            .running = now};
  }
  if (now != 0) {
    return {.code = msg::RESULT_CODE_BUSY, .why = "another mission is running", .running = now};
  }
  Shape shape = shape_of(wanted.tree);
  try {
    engine.start(std::move(wanted.tree));
  } catch (const std::exception& error) {  // a node that cannot be made: nothing changed
    return {.code = msg::RESULT_CODE_VALIDATION_FAILED, .why = std::string{error.what()} + '\n'};
  }
  shapes_[0] = std::move(shape);
  summary_.set_library_id(wanted.library_id);
  summary_.set_revision(wanted.revision);
  arguments_ = std::move(wanted.arguments);
  return {.why = {}, .effect = msg::OUTCOME_APPLIED};
}

Taken Flight::edit(Engine& engine, Edit& wanted) {
  if (flying(engine) != wanted.library_id) {
    return {};
  }
  Shape shape = shape_of(wanted.tree);
  try {
    if (!engine.edit(std::move(wanted.tree))) {  // no op changes a key: a bug in the Core
      return {.code = msg::RESULT_CODE_INTERNAL,
              .why = "the running mission did not take the edit"};
    }
  } catch (const std::exception& error) {  // a node that cannot be made: nothing changed
    return {.code = msg::RESULT_CODE_VALIDATION_FAILED, .why = std::string{error.what()} + '\n'};
  }
  edited_ = std::move(shape);
  summary_.set_revision(wanted.revision);
  return {.why = {}, .effect = msg::OUTCOME_APPLIED};
}

Taken Flight::stop(Engine& engine) {
  const bool active = engine.active() || std::exchange(waits_, false);
  engine.stop();
  return {.why = {}, .effect = active ? msg::OUTCOME_APPLIED : msg::OUTCOME_NO_EFFECT};
}

msg::ChangeEventBatch Flight::record(const std::vector<Event>& events) {
  for (const Event& event : events) {
    note(event);
  }
  changed_ = false;

  batch_.set_tick(batch_.tick() + 1);
  batch_.set_first_sequence(summary_.latest_sequence() + 1);
  summary_.set_latest_sequence(summary_.latest_sequence() + batch_.events_size());
  msg::ChangeEventBatch ended = batch_;
  batch_.clear_events();
  return ended;
}

void Flight::show(msg::GetMissionStateReply& reply) const {
  *reply.mutable_summary() = summary_;
  if (summary_.fallback_active()) {
    reply.set_role(shapes_[1].role);
  } else if (summary_.state() == msg::MISSION_STATE_RUNNING) {
    reply.set_role(shapes_[0].role);
  }
  reply.set_nodes_of_fallback(told_ == 1);
  reply.set_restart_note(restart_note_);
  reply.mutable_arguments()->Assign(arguments_.begin(), arguments_.end());
  for (const Shown& node : shapes_.at(told_).nodes) {
    if (node.status != msg::NODE_STATUS_UNSPECIFIED) {
      msg::NodeStatusChanged& known = *reply.add_nodes();
      known.set_node(node.path);
      known.set_status(node.status);
    }
  }
}

// A change of the mission's state, as a change event.
void Flight::note(msg::MissionState state, msg::MissionCause cause) {
  summary_.set_state(state);
  msg::MissionChanged& changed = *batch_.add_events()->mutable_mission();
  changed.set_state(state);
  changed.set_library_id(summary_.library_id());
  changed.set_revision(summary_.revision());
  changed.set_cause(cause);
  if (cause == msg::MISSION_CAUSE_COMMAND || cause == msg::MISSION_CAUSE_EDITED) {
    changed.set_principal(commander_);
  }
}

// The end of the fallback tree changes no state on the wire: it stays FAILED.
void Flight::note(const PhaseChanged& changed) {
  if (changed.to == Phase::Mission) {
    restart_note_.clear();
    waits_ = false;
    note(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_COMMAND);
  } else if (changed.to == Phase::Recovery) {
    note(msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FAILED);
    note(msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FALLBACK);
  } else if (changed.from == Phase::Mission && changed.cause == Cause::Command) {
    note(msg::MISSION_STATE_STOPPED, msg::MISSION_CAUSE_COMMAND);
  } else if (changed.from == Phase::Mission) {
    const bool done = changed.cause == Cause::Completed;
    note(done ? msg::MISSION_STATE_SUCCEEDED : msg::MISSION_STATE_FAILED,
         done ? msg::MISSION_CAUSE_COMPLETED : msg::MISSION_CAUSE_FAILED);
  }
  if (changed.to != Phase::Idle) {
    told_ = changed.to == Phase::Recovery ? 1 : 0;
    for (Shown& node : shapes_.at(told_).nodes) {
      node.status = msg::NODE_STATUS_UNSPECIFIED;
    }
  }
  summary_.set_fallback_active(changed.to == Phase::Recovery);
  summary_.clear_active_node();  // a new tree's nodes have yet to report
}

// One thing the engine did, as change events.
void Flight::note(const Event& event) {
  static constexpr std::array kStatuses{msg::NODE_STATUS_SUCCESS, msg::NODE_STATUS_FAILURE,
                                        msg::NODE_STATUS_RUNNING};  // in the order of Status
  if (const auto* changed = std::get_if<StatusChanged>(&event)) {
    Shown& node = shapes_.at(told_).nodes.at(changed->node);
    msg::NodeStatusChanged& status = *batch_.add_events()->mutable_node_status();
    status.set_node(node.path);
    status.set_status(changed->status ? kStatuses.at(std::to_underlying(*changed->status))
                                      : msg::NODE_STATUS_IDLE);
    node.status = status.status();
    if (changed->status == Status::Running && node.leaf) {
      summary_.set_active_node(status.node());
    } else if (changed->status != Status::Running && summary_.active_node() == status.node()) {
      summary_.clear_active_node();
    }
  } else if (const auto* fault = std::get_if<Fault>(&event)) {
    msg::FaultRaised& raised = *batch_.add_events()->mutable_fault();
    raised.set_node(fault->node ? shapes_.at(told_).nodes.at(*fault->node).path : "");
    raised.set_description(fault->what);
    summary_.set_fault_count(summary_.fault_count() + 1);
  } else if (std::holds_alternative<Edited>(event)) {
    std::map<std::string, msg::NodeStatus> known;
    for (const Shown& node : shapes_[0].nodes) {
      known.emplace(node.path, node.status);
    }
    shapes_[0] = std::move(edited_);  // the events before it named the nodes as they were
    for (Shown& node : shapes_[0].nodes) {
      node.status = known[node.path];
    }
    note(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_EDITED);
  } else if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
    note(*moved);
  }
}

}  // namespace poseidon::api
