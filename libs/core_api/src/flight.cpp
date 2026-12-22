#include "poseidon/core/api/flight.hpp"

#include <exception>
#include <set>
#include <utility>

namespace poseidon::api {

Flight::Flight(std::uint32_t boot, const Tree& fallback) : shapes_{Shape{}, shape_of(fallback)} {
  summary_.set_boot(boot);
  summary_.set_state(msg::MISSION_STATE_IDLE);
  batch_.set_boot(boot);
}

// A tree whose nodes have no IDs, the fallback tree, shows them as their index plus one.
Flight::Shape Flight::shape_of(const Tree& tree) {
  Shape shape{.role = tree.role, .nodes = {}};
  shape.nodes.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    const auto place = static_cast<std::uint32_t>(shape.nodes.size() + 1);
    shape.nodes.push_back({.id = node.id != 0 ? node.id : place, .leaf = node.children.empty()});
  }
  return shape;
}

Taken Flight::apply(Engine& engine, Command command, const std::string& client) {
  Taken taken;
  if (const auto* handoff = std::get_if<Handoff>(&command)) {
    msg::ControlChanged& changed = *batch_.add_events()->mutable_control();
    changed.set_holder(handoff->holder);
    changed.set_client_id(client);
  } else if (auto* wanted = std::get_if<Start>(&command)) {
    taken = start(engine, *wanted);
  } else if (auto* wanted = std::get_if<Edit>(&command)) {
    taken = edit(engine, *wanted);
  } else {
    taken = stop(engine);
  }
  if (taken.effect == msg::OUTCOME_APPLIED) {
    changed_ = true;
    commander_ = client;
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
    return {};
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
  const bool active = engine.active();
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
  for (const auto& [node, status] : statuses_) {
    msg::NodeStatusChanged& known = *reply.add_nodes();
    known.set_node(node);
    known.set_status(status);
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
    changed.set_client_id(commander_);
  }
}

// The end of the fallback tree changes no state on the wire: it stays FAILED.
void Flight::note(const PhaseChanged& changed) {
  if (changed.to == Phase::Mission) {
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
    statuses_.clear();
  }
  summary_.set_fallback_active(changed.to == Phase::Recovery);
  summary_.set_active_node(0);  // a new tree's nodes have yet to report
}

// How the events show the node at that index of the tree being ticked.
const Flight::Shown& Flight::shown(std::size_t index) const {
  return shapes_.at(summary_.fallback_active() ? 1 : 0).nodes.at(index);
}

// One thing the engine did, as change events.
void Flight::note(const Event& event) {
  static constexpr std::array kStatuses{msg::NODE_STATUS_SUCCESS, msg::NODE_STATUS_FAILURE,
                                        msg::NODE_STATUS_RUNNING};  // in the order of Status
  if (const auto* changed = std::get_if<StatusChanged>(&event)) {
    const Shown& node = shown(changed->node);
    msg::NodeStatusChanged& status = *batch_.add_events()->mutable_node_status();
    status.set_node(node.id);
    status.set_status(changed->status ? kStatuses.at(std::to_underlying(*changed->status))
                                      : msg::NODE_STATUS_IDLE);
    statuses_[node.id] = status.status();
    if (changed->status == Status::Running && node.leaf) {
      summary_.set_active_node(status.node());
    } else if (changed->status != Status::Running && summary_.active_node() == status.node()) {
      summary_.set_active_node(0);
    }
  } else if (const auto* fault = std::get_if<Fault>(&event)) {
    msg::FaultRaised& raised = *batch_.add_events()->mutable_fault();
    raised.set_node(fault->node ? shown(*fault->node).id : 0);
    raised.set_description(fault->what);
    summary_.set_fault_count(summary_.fault_count() + 1);
  } else if (std::holds_alternative<Edited>(event)) {
    shapes_[0] = std::move(edited_);  // the events before it named the nodes as they were
    std::set<std::uint32_t> left;
    for (const Shown& node : shapes_[0].nodes) {
      left.insert(node.id);
    }
    std::erase_if(statuses_, [&left](const auto& known) { return !left.contains(known.first); });
    note(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_EDITED);
  } else if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
    note(*moved);
  }
}

}  // namespace poseidon::api
