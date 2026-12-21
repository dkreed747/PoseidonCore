#include "poseidon/core/engine/engine.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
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

  [[nodiscard]] const Value* input(std::size_t port) const override {
    const Tree::Bound& bound = node_->ports.at(port);
    const auto* slot = std::get_if<std::size_t>(&bound);
    if (slot == nullptr) {
      return std::get_if<Value>(&bound);  // a literal, which the compiler has checked
    }
    const Value* value = engine_->board_.read(*slot);
    const Port& spec = node_->manifest->ports.at(port);
    if (const std::string_view wanted = value != nullptr ? unmet(spec, *value) : "";
        !wanted.empty()) {
      throw std::runtime_error(std::format("input port '{}' must be {}", spec.name, wanted));
    }
    return value;
  }
  void output(std::size_t port, Value value) override {
    if (const auto* slot = std::get_if<std::size_t>(&node_->ports.at(port))) {
      engine_->write(*slot, std::move(value));
    }
  }
  [[nodiscard]] Conversions* conversions(std::size_t port) const override {
    const auto* slot = std::get_if<std::size_t>(&node_->ports.at(port));
    return slot == nullptr ? nullptr : engine_->board_.conversions(*slot);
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
  std::vector<Live> live = make(tree);  // first: a tree that cannot be made stops nothing
  stop();
  load(std::move(tree), std::move(live), false);
  return true;
}

bool Engine::fall_back() {
  if (active_ || fallback_.nodes.empty()) {
    return false;
  }
  load(fallback_, make(fallback_), true);
  return true;
}

// Every node of a tree, made. The engine binds a node's ports as its manifest lists them and the
// node reads them as its class declares them, so a manifest written by hand that says otherwise
// is refused here, before a tick reads one port for another.
std::vector<Engine::Live> Engine::make(const Tree& tree) {
  std::vector<Live> live;
  live.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    live.push_back({.node = node.manifest->make(), .status = {}, .ticked = 0});
    if (live.back().node->ports() != node.manifest->ports) {
      throw std::logic_error(
          std::format("node type '{}': its manifest lists other ports than its class declares",
                      node.manifest->name));
    }
  }
  return live;
}

void Engine::load(Tree tree, std::vector<Live> live, bool fallback) {
  live_ = std::move(live);
  tree_ = std::move(tree);
  board_.open(tree_.keys);
  active_ = !tree_.nodes.empty();
  recovering_ = fallback;
  started_.reset();
  events_.emplace_back(Started{.fallback = fallback});
}

bool Engine::edit(Tree tree) {
  if (!active_ || recovering_ || tree.nodes.empty() || tree.keys != tree_.keys) {
    return false;
  }
  std::map<std::uint32_t, std::size_t> places;  // of each id in the edited tree
  for (std::size_t place = 0; place < tree.nodes.size(); ++place) {
    places.emplace(tree.nodes.at(place).id, place);
  }
  places.erase(0);
  std::vector<Live> live = make(tree);
  // A parent comes before its children, so it is judged while their statuses are still the ones
  // it last saw. All the stopping happens in the old tree, before anything moves.
  std::vector<std::pair<std::size_t, std::size_t>> kept;
  for (std::size_t index = 0; index < tree_.nodes.size(); ++index) {
    const auto place = places.find(tree_.nodes.at(index).id);
    if (place != places.end() && survives(index, tree, place->second)) {
      kept.emplace_back(index, place->second);
    } else {
      halt(index, StopReason::Edited);
      set_status(index, std::nullopt);
      if (place != places.end()) {  // new, but its parent may have counted it: see survives
        live.at(place->second).ticked = live_.at(index).ticked;
      }
    }
  }
  for (const auto& [index, place] : kept) {
    live.at(place) = std::move(live_.at(index));
  }
  tree_ = std::move(tree);
  live_ = std::move(live);
  events_.emplace_back(Edited{});
  return true;
}

bool Engine::survives(std::size_t index, const Tree& tree, std::size_t place) const {
  const Tree::Node& was = tree_.nodes.at(index);
  const Tree::Node& next = tree.nodes.at(place);
  std::size_t seen = 0;  // the children up to the last one ever ticked
  for (std::size_t child = 0; child < was.children.size(); ++child) {
    seen = live_.at(was.children.at(child)).ticked != 0 ? child + 1 : seen;
  }
  if (was.manifest != next.manifest || was.ports != next.ports || next.children.size() < seen) {
    return false;
  }
  for (std::size_t child = 0; child < seen; ++child) {
    const std::uint32_t same = tree_.nodes.at(was.children.at(child)).id;
    if (same == 0 || same != tree.nodes.at(next.children.at(child)).id) {
      return false;
    }
  }
  return true;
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
  for (auto& [key, value] : inbox) {
    try {
      const std::optional<std::size_t> slot = board_.find(key);
      if (!slot || board_.slot(*slot).role != Slot::Role::Telemetry) {
        throw std::runtime_error("'" + key + "' is not a telemetry key");
      }
      write(*slot, std::move(value));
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
      load(fallback_, make(fallback_), true);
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

void Engine::write(std::size_t slot, Value value) {
  events_.emplace_back(
      KeyWritten{.key = board_.slot(slot).key.name, .value = board_.write(slot, std::move(value))});
}

}  // namespace poseidon
