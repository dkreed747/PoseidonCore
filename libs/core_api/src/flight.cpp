#include "poseidon/core/api/flight.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <map>
#include <string>
#include <utility>

#include "poseidon/core/api/nodes.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/triton/values.hpp"

namespace poseidon::api {

Flight::Flight(std::uint32_t boot, const Tree& fallback) : shapes_{Shape{}, shape_of(fallback)} {
  summary_.set_boot(boot);
  summary_.set_state(msg::MISSION_STATE_IDLE);
  summary_.set_lease(msg::LEASE_UNHELD);
  batch_.set_boot(boot);
}

Flight::Shape Flight::shape_of(const Tree& tree) {
  Shape shape{.role = tree.role, .outputs = tree.outputs, .nodes = {}};
  shape.nodes.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    shape.nodes.push_back({.path = node.path, .type = node.type, .leaf = node.children.empty()});
  }
  return shape;
}

void Flight::set_restart_note(std::string note) { restart_note_ = as_utf8(std::move(note)); }

bool Flight::resume(Engine& engine, Start wanted, const Progress& from, int restarts) {
  Shape shape = shape_of(wanted.tree);
  if (!engine.resume(std::move(wanted.tree), from, restarts)) {
    return false;
  }
  show_started(std::move(shape), wanted);
  return true;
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
  } catch (const std::exception& error) {
    return {.code = msg::RESULT_CODE_VALIDATION_FAILED, .why = std::string{error.what()} + '\n'};
  }
  show_started(std::move(shape), wanted);
  return {.why = {}, .effect = msg::OUTCOME_APPLIED};
}

void Flight::show_started(Shape shape, Start& wanted) {
  shapes_[0] = std::move(shape);
  summary_.set_library_id(wanted.library_id);
  summary_.set_revision(wanted.revision);
  arguments_ = std::move(wanted.arguments);
}

Taken Flight::edit(Engine& engine, Edit& wanted) {
  if (flying(engine) != wanted.library_id) {
    return {};
  }
  Shape shape = shape_of(wanted.tree);
  try {
    if (!engine.edit(std::move(wanted.tree))) {
      return {.code = msg::RESULT_CODE_INTERNAL,
              .why = "the running mission did not take the edit"};
    }
  } catch (const std::exception& error) {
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
  if (summary_.state() == msg::MISSION_STATE_RUNNING) {
    reply.set_role(shapes_[0].role);
  }
  reply.set_nodes_of_fallback(told_ == 1);
  reply.set_restart_note(restart_note_);
  reply.mutable_arguments()->Assign(arguments_.begin(), arguments_.end());
  reply.mutable_outputs()->Assign(outputs_.begin(), outputs_.end());
  if (error_) {
    *reply.mutable_error() = *error_;
  }
  for (const Shown& node : shapes_.at(told_).nodes) {
    if (node.status != msg::NODE_STATUS_UNSPECIFIED) {
      msg::NodeStatusChanged& known = *reply.add_nodes();
      known.set_node(node.path);
      known.set_status(node.status);
    }
  }
}

msg::MissionChanged& Flight::note(msg::MissionState state, msg::MissionCause cause) {
  summary_.set_state(state);
  msg::MissionChanged& changed = *batch_.add_events()->mutable_mission();
  changed.set_state(state);
  changed.set_library_id(summary_.library_id());
  changed.set_revision(summary_.revision());
  changed.set_cause(cause);
  if (cause == msg::MISSION_CAUSE_COMMAND || cause == msg::MISSION_CAUSE_EDITED) {
    changed.set_principal(commander_);
  }
  return changed;
}

void Flight::complete(const Outputs& outputs) {
  std::size_t size = 0;
  for (const Tree::Output& port : shapes_[0].outputs) {
    const auto value = outputs.find(port.name);
    if (value == outputs.end()) {
      continue;
    }
    msg::PortValue sent;
    sent.set_port(port.name);
    triton::to_wire(value->second, port.type, *sent.mutable_value());
    const std::size_t more = sent.ByteSizeLong();
    if (size + more > kMaxPortValues) {
      note(Fault{.node = {},
                 .what = std::format("output '{}' is left out: it takes {} bytes, and {} is the "
                                     "most for all outputs",
                                     port.name, more, kMaxPortValues)});
      continue;
    }
    size += more;
    outputs_.push_back(std::move(sent));
  }
  note(msg::MISSION_STATE_SUCCEEDED, msg::MISSION_CAUSE_COMPLETED)
      .mutable_outputs()
      ->Assign(outputs_.begin(), outputs_.end());
}

void Flight::fail(const Fault& error) {
  msg::MissionError why;
  why.set_message(as_utf8(error.what));
  if (error.node) {
    const Shown& node = shapes_[0].nodes.at(*error.node);
    why.set_node(node.path);
    why.set_type(node.type);
  }
  *note(msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FAILED).mutable_error() = why;
  error_ = std::move(why);
}

void Flight::note(const PhaseChanged& changed) {
  if (changed.to == Phase::Mission && changed.cause == Cause::Restart) {
    note(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_RESTART);
  } else if (changed.to == Phase::Mission) {
    restart_note_.clear();
    error_.reset();
    outputs_.clear();
    note(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_COMMAND);
  } else if (changed.to == Phase::Recovery) {
    fail(changed.error.value_or(Fault{}));
    note(msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FALLBACK);
  } else if (changed.from == Phase::Mission && changed.cause == Cause::Command) {
    note(msg::MISSION_STATE_STOPPED, msg::MISSION_CAUSE_COMMAND);
  } else if (changed.from == Phase::Mission && changed.cause == Cause::Completed) {
    complete(changed.outputs);
  } else if (changed.from == Phase::Mission) {
    fail(changed.error.value_or(Fault{}));
  }
  if (changed.to != Phase::Idle) {
    told_ = changed.to == Phase::Recovery ? 1 : 0;
    for (Shown& node : shapes_.at(told_).nodes) {
      node.status = msg::NODE_STATUS_UNSPECIFIED;
    }
  }
  summary_.set_fallback_active(changed.to == Phase::Recovery);
  summary_.clear_active_node();
}

void Flight::note(const Event& event) {
  if (const auto* changed = std::get_if<StatusChanged>(&event)) {
    Shown& node = shapes_.at(told_).nodes.at(changed->node);
    msg::NodeStatusChanged& status = *batch_.add_events()->mutable_node_status();
    status.set_node(node.path);
    status.set_status(shown(changed->status));
    node.status = status.status();
    if (changed->status == Status::Running && node.leaf) {
      summary_.set_active_node(status.node());
    } else if (changed->status != Status::Running && summary_.active_node() == status.node()) {
      summary_.clear_active_node();
    }
  } else if (const auto* fault = std::get_if<Fault>(&event)) {
    msg::FaultRaised& raised = *batch_.add_events()->mutable_fault();
    raised.set_node(fault->node ? shapes_.at(told_).nodes.at(*fault->node).path : "");
    raised.set_description(as_utf8(fault->what));
    summary_.set_fault_count(summary_.fault_count() + 1);
  } else if (std::holds_alternative<Edited>(event)) {
    std::map<std::string, msg::NodeStatus> known;
    for (const Shown& node : shapes_[0].nodes) {
      known.emplace(node.path, node.status);
    }
    shapes_[0] = std::move(edited_);
    for (Shown& node : shapes_[0].nodes) {
      node.status = known[node.path];
    }
    note(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_EDITED);
  } else if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
    note(*moved);
  }
}

}  // namespace poseidon::api
