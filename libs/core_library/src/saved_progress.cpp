#include "poseidon/core/saved_progress.hpp"

#include <algorithm>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/value.hpp"

namespace poseidon {
namespace {
constexpr const char* kSuccess = "success";
constexpr const char* kFailure = "failure";

Record record_of(const Arguments& values) {
  Record record;
  for (const auto& [name, value] : values) {
    record.push_back({.name = name, .value = value});
  }
  return record;
}

Arguments values_in(const Value& value) {
  Arguments values;
  for (const Field& field : std::get<Record>(value)) {
    values.emplace(field.name, field.value);
  }
  return values;
}

std::optional<Status> result_in(const Value& value) {
  if (std::holds_alternative<std::monostate>(value)) {
    return std::nullopt;
  }
  const auto& word = std::get<std::string>(value);
  if (word != kSuccess && word != kFailure) {
    throw std::invalid_argument("a node cannot have ended as '" + word + "'");
  }
  return word == kSuccess ? Status::Success : Status::Failure;
}
}  // namespace

std::string to_yaml(const Progress& progress) {
  List nodes;
  for (const Progress::Node& node : progress.nodes) {
    List saved{Value{}};
    if (node.result) {
      saved.front() = Value{*node.result == Status::Success ? kSuccess : kFailure};
    }
    saved.insert(saved.end(), node.states.begin(), node.states.end());
    nodes.emplace_back(std::move(saved));
  }
  return to_yaml(Value{Record{{.name = "arguments", .value = record_of(progress.arguments)},
                              {.name = "keys", .value = record_of(progress.keys)},
                              {.name = "nodes", .value = std::move(nodes)}}});
}

std::expected<Progress, std::string> progress_from_yaml(const std::string& text) {
  if (text.empty()) {
    return std::unexpected{"no progress is on record"};
  }
  const auto read = value_from_yaml(text);
  if (!read) {
    return std::unexpected{"the progress on record cannot be read: " + read.error()};
  }
  try {
    const Arguments parts = values_in(*read);
    Progress progress{.arguments = values_in(parts.at("arguments")),
                      .keys = values_in(parts.at("keys")),
                      .nodes = {}};
    for (const Value& saved : std::get<List>(parts.at("nodes"))) {
      const List& node = std::get<List>(saved);
      progress.nodes.push_back(
          {.result = result_in(node.at(0)), .states = {node.begin() + 1, node.end()}});
    }
    return progress;
  } catch (const std::exception& error) {
    return std::unexpected{std::string{"the progress on record is damaged: "} + error.what()};
  }
}

const std::shared_ptr<const Progress>& LatestProgress::after(Engine& engine,
                                                             const std::vector<Event>& happened,
                                                             double now) {
  if (engine.mission().phase != Phase::Mission || engine.mission().hash.empty()) {
    latest_.reset();
    return latest_;
  }
  const auto had = [&happened](const auto& wanted) {
    return std::ranges::any_of(happened, wanted);
  };
  const bool other_tree = had([](const Event& event) {
    return std::holds_alternative<PhaseChanged>(event) || std::holds_alternative<Edited>(event);
  });
  const bool ended = had([](const Event& event) {
    const auto* changed = std::get_if<StatusChanged>(&event);
    return changed != nullptr && changed->status && changed->status != Status::Running;
  });
  if (latest_ != nullptr && !other_tree && now - looked_ < kPeriodSeconds &&
      (!ended || now - changed_ < kPeriodSeconds)) {
    return latest_;
  }
  looked_ = now;
  Progress progress = engine.progress();
  if (latest_ == nullptr || *latest_ != progress) {
    latest_ = std::make_shared<const Progress>(std::move(progress));
    changed_ = now;
  }
  return latest_;
}

}  // namespace poseidon
