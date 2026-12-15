#include "poseidon/core/engine/engine.hpp"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <utility>

namespace poseidon {
namespace {
// What the exception being handled says. Call only inside a catch block.
std::string what() {
  try {
    throw;
  } catch (const std::exception& error) {
    return error.what();
  } catch (...) {
    return "unknown exception";
  }
}
}  // namespace
// A node's view of the engine: its own ports and children, nothing else.
class Engine::Context final : public TickContext {
 public:
  Context(Engine& engine, std::size_t index)
      : engine_{&engine}, index_{index}, node_{&engine.tree_.nodes.at(index)} {}

  [[nodiscard]] const Value* input(std::string_view port) const override {
    const Tree::Bound& bound = node_->ports.at(find(port));
    if (const auto* slot = std::get_if<std::size_t>(&bound)) {
      return engine_->board_.read(*slot);
    }
    return std::get_if<Value>(&bound);
  }
  void output(std::string_view port, Value value) override {
    const std::size_t found = find(port);
    if (node_->manifest->ports.at(found).direction != Port::Direction::Out) {
      throw std::runtime_error("port '" + std::string{port} + "' is not an output");
    }
    if (const auto* slot = std::get_if<std::size_t>(&node_->ports.at(found))) {
      engine_->write(*slot, value);
    }
  }
  [[nodiscard]] double now() const override { return engine_->board_.now(); }
  void fault(std::string_view what) override {
    engine_->events_.emplace_back(Fault{.node = index_, .what = std::string{what}});
  }
  [[nodiscard]] std::size_t child_count() const override { return node_->children.size(); }
  Status tick_child(std::size_t index) override {
    return engine_->tick_node(node_->children.at(index));
  }
  // Stops this node. A throw from stop is a fault, like any other.
  void stop(StopReason why) {
    try {
      engine_->live_.at(index_).node->stop(*this, why);
    } catch (...) {
      fault(what());
    }
  }

 private:
  [[nodiscard]] std::size_t find(std::string_view port) const {
    const auto& ports = node_->manifest->ports;
    const auto found = std::ranges::find(ports, port, &Port::name);
    if (found == ports.end()) {
      throw std::runtime_error("no port '" + std::string{port} + "'");
    }
    return static_cast<std::size_t>(found - ports.begin());
  }

  Engine* engine_;
  std::size_t index_;
  const Tree::Node* node_;
};

Engine::Engine(const Registry& registry, EventSink sink,
               const std::map<std::string, Settings, std::less<>>& io_settings)
    : board_{registry}, sink_{std::move(sink)} {
  for (const auto& [name, settings] : io_settings) {
    if (!std::ranges::contains(registry.ios(), name, &IoManifest::name)) {
      throw std::invalid_argument("settings for '" + name + "', which is not a registered Io");
    }
  }
  for (const IoManifest& manifest : registry.ios()) {
    const auto found = io_settings.find(manifest.name);
    ios_.push_back(manifest.make(*this, found == io_settings.end() ? Settings{} : found->second));
  }
}

Engine::~Engine() { stop(); }

void Engine::push(std::string_view key, Value value) {
  const std::scoped_lock lock{mutex_};
  inbox_.insert_or_assign(std::string{key}, std::move(value));
}

bool Engine::start(Tree tree, bool replace) {
  if (active_ && !recovering_ && !replace) {
    return false;
  }
  stop();
  load(std::move(tree), false);
  return true;
}

void Engine::load(Tree tree, bool fallback) {
  tree_ = std::move(tree);
  board_.open(tree_.keys);
  live_.clear();
  for (const Tree::Node& node : tree_.nodes) {
    live_.push_back({.node = node.manifest->make(), .status = {}, .ticked = 0});
  }
  active_ = !tree_.nodes.empty();
  recovering_ = fallback;
  started_.reset();
  events_.emplace_back(Started{.fallback = fallback});
}

void Engine::stop() {
  if (std::exchange(active_, false)) {
    halt(0, StopReason::MissionStopped);
  }
}

std::optional<Status> Engine::tick(double now) {
  board_.advance(now);
  decltype(inbox_) inbox;
  {
    const std::scoped_lock lock{mutex_};
    inbox.swap(inbox_);
  }
  for (const auto& [key, value] : inbox) {
    try {
      const std::optional<std::size_t> slot = board_.find(key);
      if (!slot || board_.slot(*slot).role != Slot::Role::Telemetry) {
        throw std::runtime_error("'" + key + "' is not a telemetry key");
      }
      write(*slot, value);
    } catch (const std::exception& error) {
      events_.emplace_back(Fault{.node = {}, .what = error.what()});
    }
  }

  std::optional<Status> result;
  if (active_) {
    started_ = started_.value_or(now);
    if (!recovering_ && now - *started_ > time_limit_) {
      events_.emplace_back(Fault{.node = {}, .what = "the mission ran past its time limit"});
      halt(0, StopReason::MissionStopped);
      result = Status::Failure;
    } else {
      result = tick_node(0);
    }
    active_ = result == Status::Running;
    if (result == Status::Failure && !recovering_ && !fallback_.nodes.empty()) {
      load(fallback_, true);
    }
  }

  for (const std::unique_ptr<Io>& output : ios_) {
    try {
      output->send(board_);
    } catch (...) {
      events_.emplace_back(Fault{.node = {}, .what = what()});
    }
  }

  if (sink_) {
    sink_(now, events_);
  }
  events_.clear();
  return result;
}

Status Engine::tick_node(std::size_t index) {
  Context ctx{*this, index};
  Status status = Status::Failure;
  try {
    status = live_.at(index).node->tick(ctx);
  } catch (...) {
    ctx.fault(what());
    ctx.stop(StopReason::Completed);  // a throw ends the node like a failure does
  }
  // A child left running that will not be ticked again is stopped here, so no parent can forget.
  for (const std::size_t child : tree_.nodes.at(index).children) {
    if (status != Status::Running || live_.at(child).ticked != board_.tick()) {
      halt(child, StopReason::Preempted);
    }
  }
  live_.at(index).ticked = board_.tick();
  set_status(index, status);
  return status;
}

void Engine::halt(std::size_t index, StopReason why) {
  if (live_.at(index).status != Status::Running) {
    return;
  }
  for (const std::size_t child : tree_.nodes.at(index).children) {
    halt(child, why);
  }
  Context ctx{*this, index};
  ctx.stop(why);
  set_status(index, std::nullopt);
}

void Engine::set_status(std::size_t index, std::optional<Status> status) {
  if (std::exchange(live_.at(index).status, status) != status) {
    events_.emplace_back(StatusChanged{.node = index, .status = status});
  }
}

void Engine::write(std::size_t slot, const Value& value) {
  events_.emplace_back(
      KeyWritten{.key = board_.slot(slot).key.name, .value = board_.write(slot, value)});
}

}  // namespace poseidon
