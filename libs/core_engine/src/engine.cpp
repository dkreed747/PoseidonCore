#include "poseidon/core/engine/engine.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <utility>
#include <variant>

#include "poseidon/core/engine/composite.hpp"

namespace poseidon {
namespace {
// NOLINTNEXTLINE(misc-no-recursion)
void must_be_savable(const Value& value) {
  if (const auto* text = std::get_if<std::string>(&value); text != nullptr && !is_utf8(*text)) {
    throw std::invalid_argument("it holds text that is not UTF-8");
  }
  if (const auto* list = std::get_if<List>(&value)) {
    for (const Value& item : *list) {
      must_be_savable(item);
    }
  }
  if (const auto* record = std::get_if<Record>(&value)) {
    for (const Field& field : *record) {
      must_be_savable(field.value);
    }
  }
}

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
class Engine::Context final : public CompositeContext {
 public:
  Context(Engine& engine, std::size_t index)
      : engine_{&engine}, index_{index}, node_{&engine.tree_->nodes.at(index)} {}

  [[nodiscard]] Reading input(std::size_t port) const override {
    const Tree::Bound& bound = node_->ports.at(port);
    const auto* slot = std::get_if<std::size_t>(&bound);
    const auto* peer = std::get_if<PeerKey>(&bound);
    if (slot == nullptr && peer == nullptr) {
      return {.stored = std::get_if<Stored>(&bound)};
    }
    const Reading reading = peer == nullptr ? engine_->board_.read(*slot)
                                            : engine_->followed_.at(*peer).slot.read(now());
    const Port& spec = node_->manifest->ports.at(port);
    if (const std::string_view wanted =
            reading.stored != nullptr ? unmet(spec, reading.stored->value()) : "";
        !wanted.empty()) {
      throw std::runtime_error(std::format("input port '{}' must be {}", spec.name, wanted));
    }
    return reading;
  }
  void output(std::size_t port, Value value) override {
    if (const auto* slot = std::get_if<std::size_t>(&node_->ports.at(port))) {
      if (engine_->board_.slot(*slot).role == Slot::Role::Command) {
        engine_->claim(*slot, index_);
      }
      engine_->write(*slot, std::move(value));
    }
  }
  [[nodiscard]] double now() const override { return engine_->board_.now(); }
  void fault(std::string_view what) override {
    engine_->events_.emplace_back(Fault{.node = index_, .what = std::string{what}});
  }
  [[nodiscard]] std::size_t child_count() const override { return node_->children.size(); }
  Status tick_child() override { return tick_child(0); }
  Status tick_child(std::size_t index) override {
    last_ = node_->children.at(index);
    return engine_->tick_node(last_);
  }
  [[nodiscard]] std::optional<Status> child_result(std::size_t index) const override {
    return engine_->live_.at(node_->children.at(index)).result;
  }
  void clear_child_results() override {
    for (const std::size_t child : node_->children) {
      engine_->live_.at(child).result.reset();
    }
  }
  [[nodiscard]] std::size_t last() const { return last_; }
  void stop(StopReason why) {
    try {
      engine_->live_.at(index_).node->stop(*this, why);
    } catch (...) {
      fault(what());
    }
  }
  void report() {
    if (auto missed = missed_peer()) {
      engine_->missed_ = Fault{.node = index_, .what = std::move(*missed)};
    } else {
      fault(what());
    }
  }

 private:
  [[nodiscard]] std::optional<std::string> missed_peer() const {
    try {
      throw;
    } catch (const NoValue& none) {
      const auto peer = none.key() == nullptr ? std::nullopt : peer_key(none.key()->name);
      if (!peer) {
        return std::nullopt;
      }
      if (engine_->followed_.at(*peer).slot.value) {
        return none.what();
      }
      return std::format("heard no '{}' from a robot with the role '{}'", peer->key, peer->role);
    } catch (...) {
      return std::nullopt;
    }
  }

  Engine* engine_;
  std::size_t index_;
  const Tree::Node* node_;
  std::size_t last_ = 0;
};

class Engine::Inlet final : public Ingest {
 public:
  Inlet(Engine& engine, const IoManifest& manifest)
      : engine_{&engine}, io_{manifest.name}, declared_{manifest.telemetry} {}
  void push(std::string_view key, Value value) override {
    const std::scoped_lock lock{engine_->mutex_};
    if (std::ranges::contains(declared_, key, &Key::name)) {
      engine_->inbox_.samples.insert_or_assign(std::string{key}, std::move(value));
    } else {
      engine_->inbox_.refused.insert(
          std::format("Io '{}' pushed '{}', which it does not declare as telemetry", io_, key));
    }
  }

 private:
  Engine* engine_;
  std::string io_;
  std::vector<Key> declared_;
};

void add_team(Registry& registry) {
  registry.add(IoManifest{
      .name = std::string{kTeamIo},
      .description = "The Core's own: the other robots, and silence towards them.",
      .telemetry = {telemetry(std::string{kPeers}, type_of<std::vector<team::Peer>>(),
                              "Every other robot that this one has known of.")},
      .commands = {command(std::string{team::kSilentUntil}, Type::Float,
                           "Until when the robot only listens, by the Core's clock.", 2)},
      .make = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
        return std::make_unique<Io>();
      }});
}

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
    inlets_.push_back(std::make_unique<Inlet>(*this, manifest));
    ios_.push_back(
        manifest.make(*inlets_.back(), found == io_settings.end() ? Settings{} : found->second));
  }
}

Engine::~Engine() {
  stop();
  send();
}

std::optional<double> Engine::silent_until() const {
  const Value* until = board_.get(team::kSilentUntil);
  return until == nullptr ? std::nullopt : std::optional{from_value<double>(*until)};
}

void Engine::send() {
  for (const std::unique_ptr<Io>& output : ios_) {
    try {
      output->send(board_);
    } catch (...) {
      events_.emplace_back(Fault{.node = {}, .what = what()});
    }
  }
}

bool Engine::start(Tree tree, bool replace) {
  if (tree.nodes.empty() || (mission_.phase == Phase::Mission && !replace)) {
    return false;
  }
  std::vector<Live> live = make(tree);
  begin(std::move(tree), std::move(live), 0, Cause::Command);
  return true;
}

bool Engine::resume(Tree tree, const Progress& from, int restarts) {
  if (tree.nodes.empty() || active()) {
    return false;
  }
  std::vector<Live> live = make(tree);
  restore(tree, live, from);
  begin(std::move(tree), std::move(live), restarts, Cause::Restart);
  for (const auto& [key, value] : from.keys) {
    if (const auto slot = board_.find(key)) {
      write(*slot, value);
    }
  }
  wants_telemetry_ = true;
  return true;
}

void Engine::begin(Tree tree, std::vector<Live> live, int restarts, Cause why) {
  std::vector<Live> ready;
  if (tree.wants_fallback) {
    ready = ready_.empty() ? make_fallback(fallback_) : std::exchange(ready_, {});
  }
  stop();
  ready_ = std::move(ready);
  Mission next{.phase = Phase::Mission,
               .name = tree.name,
               .restarts = restarts,
               .hash = tree.hash,
               .wants_fallback = tree.wants_fallback,
               .edits = tree.edits};
  load(std::move(tree), std::move(live), std::move(next), why);
}

void Engine::restore(const Tree& tree, std::vector<Live>& live, const Progress& from) {
  if (from.nodes.size() != live.size()) {
    throw std::invalid_argument(std::format("the progress is of a tree of {} nodes, not {}",
                                            from.nodes.size(), live.size()));
  }
  for (const auto& [name, value] : from.keys) {
    const auto key = tree.keys->find(name);
    if (key != tree.keys->end() && !coerce(value, key->second)) {
      throw std::invalid_argument("the progress has another type for key '" + name + "'");
    }
  }
  for (std::size_t index = 0; index < live.size(); ++index) {
    const Progress::Node& saved = from.nodes.at(index);
    const std::vector<detail::AnyState*>& states = live.at(index).node->states();
    try {
      if (saved.states.size() != states.size()) {
        throw std::invalid_argument(std::format("it has {} of `State`, and the record {}",
                                                states.size(), saved.states.size()));
      }
      for (std::size_t state = 0; state < states.size(); ++state) {
        states.at(state)->restore(saved.states.at(state));
      }
    } catch (const std::exception& error) {
      throw std::invalid_argument(
          std::format("node {} ({}) cannot take its progress, as after a change of its plugin: {}",
                      tree.nodes.at(index).path, tree.nodes.at(index).type, error.what()));
    }
    live.at(index).result = saved.result;
    live.at(index).begun = true;
  }
}

Progress Engine::progress() {
  if (mission_.phase != Phase::Mission) {
    return left_;
  }
  Progress so_far{.arguments = tree_->arguments, .keys = {}, .nodes = {}};
  for (const auto& [name, type] : *tree_->keys) {
    if (const Value* value = board_.get(name)) {
      try {
        must_be_savable(*value);
        so_far.keys.emplace(name, *value);
      } catch (...) {
        if (unsaved_keys_.insert(name).second) {
          fault(std::format("key '{}' cannot be saved: {}", name, what()));
        }
      }
    }
  }
  for (std::size_t index = 0; index < live_.size(); ++index) {
    Live& live = live_.at(index);
    Progress::Node& saved = so_far.nodes.emplace_back(live.result, List{});
    for (detail::AnyState* state : live.node->states()) {
      try {
        Value value = state->save();
        must_be_savable(value);
        saved.states.push_back(std::move(value));
      } catch (...) {
        if (!std::exchange(live.unsaved, true)) {
          events_.emplace_back(Fault{.node = index, .what = "a State cannot be saved: " + what()});
        }
        saved.states.push_back(state->initial());
      }
    }
  }
  so_far.nodes.front().result.reset();
  return so_far;
}

void Engine::set_fallback(Tree tree) {
  std::vector<Live> ready;
  if (mission_.phase == Phase::Mission && mission_.wants_fallback) {
    ready = make_fallback(tree);
  }
  fallback_ = std::move(tree);
  ready_ = std::move(ready);
}

std::vector<Engine::Live> Engine::make_fallback(const Tree& tree) {
  try {
    return make(tree);
  } catch (...) {
    throw std::runtime_error("the fallback tree cannot be made: " + what());
  }
}

bool Engine::fall_back(Mission interrupted, std::string why) {
  if (active() || fallback_.nodes.empty()) {
    return false;
  }
  interrupted.phase = Phase::Recovery;
  load(fallback_, make_fallback(fallback_), std::move(interrupted), Cause::Restart,
       Fault{.node = {}, .what = std::move(why)});
  wants_telemetry_ = true;
  return true;
}

bool Engine::hold_for_telemetry(double now) {
  if (!wants_telemetry_) {
    return false;
  }
  const std::set<std::string> missing = required_and_unset(*tree_);
  waits_until_ = waits_until_.value_or(now + kLongestWaitForTelemetry);
  wants_telemetry_ = !missing.empty() && now < *waits_until_;
  if (!missing.empty() && !wants_telemetry_) {
    std::string names;
    for (const std::string& name : missing) {
      names += (names.empty() ? "'" : ", '") + name + "'";
    }
    fault(std::format("the tree starts without a value of {}, after a wait of {} s", names,
                      kLongestWaitForTelemetry));
  }
  return wants_telemetry_;
}

std::vector<std::string> Engine::required_telemetry_without_value(const Tree& tree) {
  std::set<std::string> names = required_and_unset(tree);
  const std::scoped_lock lock{mutex_};
  std::erase_if(names, [this](const std::string& name) { return inbox_.samples.contains(name); });
  return {names.begin(), names.end()};
}

std::set<std::string> Engine::required_and_unset(const Tree& tree) {
  std::set<std::string> names;
  for (const Tree::Node& node : tree.nodes) {
    for (std::size_t port = 0; port < node.ports.size(); ++port) {
      const auto* index = std::get_if<std::size_t>(&node.ports[port]);
      if (index == nullptr || *index >= board_.size() ||
          node.manifest->ports[port].type.kind == Type::Optional) {
        continue;
      }
      const Slot& slot = board_.slot(*index);
      if (slot.role == Slot::Role::Telemetry && board_.read(*index).stored == nullptr &&
          slot.key.name != kPeers) {
        names.insert(slot.key.name);
      }
    }
  }
  return names;
}

Engine::Live Engine::make(const Tree::Node& node) {
  Live live;
  try {
    live.node = node.manifest->make();
  } catch (...) {
    throw std::runtime_error(
        std::format("node type '{}' cannot be made: {}", node.manifest->name, what()));
  }
  if (live.node->ports() != node.manifest->ports) {
    throw std::logic_error(
        std::format("node type '{}': its manifest lists other ports than its class declares",
                    node.manifest->name));
  }
  return live;
}

std::vector<Engine::Live> Engine::make(const Tree& tree) {
  std::vector<Live> live;
  live.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    live.push_back(make(node));
  }
  return live;
}

void Engine::load(Tree tree, std::vector<Live> live, Mission next, Cause why,
                  std::optional<Fault> error) {
  live_ = std::move(live);
  tree_ = std::make_shared<const Tree>(std::move(tree));
  board_.open(*tree_->keys);
  follow_peers();
  started_.reset();
  wants_telemetry_ = false;
  waits_until_.reset();
  unsaved_keys_.clear();
  enter(std::move(next), why, std::move(error));
  for (std::size_t index = 0; index < live_.size(); ++index) {
    set_status(index, live_.at(index).result);
  }
}

Outputs Engine::outputs() const {
  Outputs all;
  for (const Tree::Output& output : tree_->outputs) {
    if (const auto& held = board_.slot(output.slot).value; held != nullptr) {
      all.emplace(output.name, held->value());
    }
  }
  return all;
}

void Engine::enter(Mission next, Cause why, std::optional<Fault> error, Outputs outputs) {
  events_.emplace_back(PhaseChanged{.from = mission_.phase,
                                    .to = next.phase,
                                    .cause = why,
                                    .took_over = next.phase == Phase::Idle ? nullptr : tree_,
                                    .error = std::move(error),
                                    .outputs = std::move(outputs)});
  mission_ = std::move(next);
  held_.clear();
  if (!active()) {
    followed_.clear();
    ready_.clear();
    live_.clear();
    wants_telemetry_ = false;
  }
}

bool Engine::edit(Tree tree) {
  if (mission_.phase != Phase::Mission || tree.nodes.empty() || *tree.keys != *tree_->keys ||
      tree.wants_fallback != tree_->wants_fallback) {
    return false;
  }
  std::map<std::string_view, std::size_t> places;
  for (std::size_t index = 0; index < tree_->nodes.size(); ++index) {
    places.emplace(tree_->nodes.at(index).path, index);
  }
  std::vector<Live> live(tree.nodes.size());
  std::vector<std::optional<std::size_t>> goes_to(tree_->nodes.size());
  for (std::size_t place = 0; place < tree.nodes.size(); ++place) {
    const Tree::Node& next = tree.nodes.at(place);
    const auto was = places.find(next.path);
    if (was != places.end() && tree_->nodes.at(was->second).type == next.type) {
      goes_to.at(was->second) = place;
    } else {
      live.at(place) = make(next);
    }
  }
  for (std::size_t index = 0; index < tree_->nodes.size(); ++index) {
    const Tree::Node& was = tree_->nodes.at(index);
    const std::optional<std::size_t> place = goes_to.at(index);
    if (!place) {
      halt(index, StopReason::Edited);
      set_status(index, std::nullopt);
    } else if (was.manifest->kind == Kind::Action && was.ports != tree.nodes.at(*place).ports) {
      halt(index, StopReason::Edited);
    }
  }
  std::vector<Held> held;
  for (Held command : held_) {
    const std::optional<std::size_t> place = goes_to.at(command.node);
    if (place && std::ranges::contains(tree.nodes.at(*place).ports, Tree::Bound{command.slot})) {
      command.node = *place;
      held.push_back(command);
    }
  }
  held_ = std::move(held);
  for (std::size_t index = 0; index < tree_->nodes.size(); ++index) {
    if (const std::optional<std::size_t> place = goes_to.at(index)) {
      live.at(*place) = std::move(live_.at(index));
    }
  }
  tree.keys = tree_->keys;
  tree_ = std::make_shared<const Tree>(std::move(tree));
  live_ = std::move(live);
  mission_.hash = tree_->hash;
  mission_.edits = tree_->edits;
  follow_peers();
  events_.emplace_back(Edited{.tree = tree_});
  return true;
}

void Engine::stop() {
  left_ = {};
  if (active()) {
    halt(0, StopReason::MissionStopped);
    clear_commands();
    enter({}, Cause::Command);
  }
}

std::optional<Status> Engine::tick(double now) {
  board_.advance(now);
  std::erase_if(held_,
                [this](const Held& held) { return live_.at(held.node).status != Status::Running; });
  Inbox inbox;
  {
    const std::scoped_lock lock{mutex_};
    std::swap(inbox, inbox_);
  }
  for (const std::string& what : inbox.refused) {
    fault(what);
  }
  for (auto& [key, value] : inbox.samples) {
    try {
      if (const auto slot = board_.find(key)) {
        write(*slot, std::move(value));
      }
    } catch (const std::exception& error) {
      events_.emplace_back(Fault{.node = {}, .what = error.what()});
    }
  }
  hear_peers();

  std::optional<Status> result;
  if (active() && !hold_for_telemetry(now)) {
    result = tick_mission(now);
  }

  send();

  if (sink_) {
    sink_(now, events_);
  }
  events_.clear();
  if (!active()) {
    clear_commands();
  }
  return result;
}

Status Engine::tick_mission(double now) {
  const bool recovering = mission_.phase == Phase::Recovery;
  std::optional<Fault> error;
  const auto tick_tree = [this, &error] {
    const std::size_t before = events_.size();
    const Status status = tick_root();
    error = status == Status::Failure ? std::optional{blame(before)} : std::nullopt;
    return status;
  };
  started_ = started_.value_or(now);
  Status result = Status::Failure;
  if (!recovering && now - *started_ > time_limit_) {
    error = Fault{.node = {}, .what = "the mission ran past its time limit"};
    events_.emplace_back(*error);
    halt(0, StopReason::MissionStopped);
  } else {
    result = tick_tree();
  }
  Status flying = result;
  if (result == Status::Failure && !recovering) {
    left_ = progress();
    if (!ready_.empty()) {
      Mission next = mission_;
      next.phase = Phase::Recovery;
      next.restarts = 0;
      load(fallback_, std::exchange(ready_, {}), std::move(next), Cause::Failed, error);
      clear_commands();
      hear_peers();
      flying = tick_tree();
    }
  }
  if (flying != Status::Running) {
    const bool done = flying == Status::Success;
    enter({}, done ? Cause::Completed : Cause::Failed, std::move(error),
          done && mission_.phase == Phase::Mission ? outputs() : Outputs{});
  }
  return result;
}

Fault Engine::blame(std::size_t before) const {
  const auto failed = [this](std::size_t child) {
    const Live& live = live_.at(child);
    return live.status == Status::Failure && live.ticked == board_.tick();
  };
  std::size_t lowest = 0;
  for (bool deeper = !live_.front().broke; deeper;) {
    const auto last = std::ranges::find_last_if(tree_->nodes.at(lowest).children, failed);
    deeper = !last.empty();
    lowest = deeper ? last.front() : lowest;
    deeper = deeper && !live_.at(lowest).broke;
  }
  Fault error{.node = lowest, .what = {}};
  for (const Event& event : events_ | std::views::drop(before)) {
    if (const auto* fault = std::get_if<Fault>(&event);
        fault != nullptr && fault->node == error.node) {
      error.what += (error.what.empty() ? "" : "; ") + fault->what;
    }
  }
  return error;
}

Status Engine::tick_root() {
  missed_.reset();
  const Status status = tick_node(0);
  if (status == Status::Failure && missed_) {
    events_.emplace_back(*missed_);
  }
  Visited visited;
  visited.by_node.reserve(live_.size());
  for (const Live& live : live_) {
    visited.by_node.push_back(live.ticked == board_.tick());
  }
  events_.emplace_back(std::move(visited));
  return status;
}

Status Engine::tick_node(std::size_t index) {
  Live& live = live_.at(index);
  if (live.status != Status::Running && live.ticked == board_.tick()) {
    forget(index);
  }
  live.begun = true;
  live.broke = false;
  Context ctx{*this, index};
  Status status = Status::Failure;
  try {
    status = live.node->tick(ctx);
  } catch (...) {
    live.broke = true;
    ctx.report();
    ctx.stop(StopReason::Completed);
  }
  for (const std::size_t child : tree_->nodes.at(index).children) {
    Live& below = live_.at(child);
    const bool ran = below.status == Status::Running || below.ticked == board_.tick();
    if (status != Status::Running || below.ticked != board_.tick()) {
      halt(child, StopReason::Preempted);
    }
    if (status == Status::Failure && below.result == Status::Failure) {
      below.result.reset();
    }
    const bool unfinished =
        status == Status::Failure &&
        (!below.status || (below.status == Status::Failure && child == ctx.last()));
    if (ran && below.status != Status::Running && !unfinished) {
      forget(child);
    }
  }
  live.ticked = board_.tick();
  live.result = status == Status::Running ? std::nullopt : std::optional{status};
  set_status(index, status);
  return status;
}

void Engine::forget(std::size_t index) {
  if (!std::exchange(live_.at(index).begun, false)) {
    return;
  }
  for (detail::AnyState* state : live_.at(index).node->states()) {
    if (state->lasts() == Lasts::Run) {
      state->clear();
    }
  }
  for (const std::size_t child : tree_->nodes.at(index).children) {
    live_.at(child).result.reset();
    forget(child);
  }
}

void Engine::halt(std::size_t index, StopReason why) {
  if (live_.at(index).status != Status::Running) {
    return;
  }
  for (const std::size_t child : tree_->nodes.at(index).children) {
    halt(child, why);
  }
  Context ctx{*this, index};
  ctx.stop(why);
  set_status(index, std::nullopt);
  for (const Held& held : held_) {
    if (held.node == index && held.tick == board_.slot(held.slot).tick) {
      clear(held.slot);
    }
  }
}

void Engine::set_status(std::size_t index, std::optional<Status> status) {
  if (std::exchange(live_.at(index).status, status) != status) {
    events_.emplace_back(StatusChanged{.node = index, .status = status});
  }
}

void Engine::claim(std::size_t slot, std::size_t node) {
  const Key& key = board_.slot(slot).key;
  for (const Held& held : held_) {
    if (held.slot != slot) {
      continue;
    }
    if (held.node == node) {
      if (held.tick == board_.tick()) {
        throw std::runtime_error(
            std::format("command key '{}' was written twice in one tick", key.name));
      }
      continue;
    }
    const Live& holder = live_.at(held.node);
    const std::size_t parent = common(held.node, node);
    const bool passes = parent != held.node &&
                        tree_->nodes.at(parent).manifest->name != "Parallel" &&
                        (holder.status != Status::Running || holder.ticked != board_.tick());
    if (!passes && board_.now() - held.written <= key.max_age_s) {
      const auto named = [this](std::size_t index) {
        const Tree::Node& which = tree_->nodes.at(index);
        return std::format("node {} ({})", which.path, which.type);
      };
      throw std::runtime_error(std::format(
          "{} cannot command key '{}': {} has it, and nodes that run together cannot share a "
          "command",
          named(node), key.name, named(held.node)));
    }
  }
  std::erase_if(held_, [&](const Held& held) { return held.slot == slot && held.node == node; });
  held_.push_back({.slot = slot, .node = node, .written = board_.now(), .tick = board_.tick()});
}

std::size_t Engine::common(std::size_t one, std::size_t other) const {
  std::size_t node = 0;
  while (node != one && node != other) {
    const std::vector<std::size_t>& children = tree_->nodes.at(node).children;
    const auto next = std::prev(std::ranges::upper_bound(children, one));
    if (next != std::prev(std::ranges::upper_bound(children, other))) {
      break;
    }
    node = *next;
  }
  return node;
}

void Engine::write(std::size_t slot, Value value) {
  const std::shared_ptr<const Stored> stored = board_.write(slot, std::move(value));
  events_.emplace_back(KeyWritten{
      .key = board_.slot(slot).key.name, .value = stored, .written = board_.slot(slot).written});
}

void Engine::clear(std::size_t slot) {
  if (board_.slot(slot).value) {
    board_.release(slot);
    events_.emplace_back(KeyCleared{.key = board_.slot(slot).key.name});
  }
}

void Engine::clear_commands() {
  for (std::size_t slot = 0; slot < board_.size(); ++slot) {
    if (board_.slot(slot).role == Slot::Role::Command) {
      clear(slot);
    }
  }
}

std::set<std::string> Engine::keys_read_of_peers() const {
  std::set<std::string> keys;
  for (const PeerKey& peer : followed_ | std::views::keys) {
    keys.insert(peer.key);
  }
  if (!ready_.empty()) {
    for (const PeerKey& peer : peers_of(fallback_)) {
      keys.insert(peer.key);
    }
  }
  return keys;
}

void Engine::follow_peers() {
  std::map<PeerKey, Followed> next;
  for (const PeerKey& peer : peers_of(*tree_)) {
    if (auto known = followed_.extract(peer)) {
      next.insert(std::move(known));
      continue;
    }
    Key key = key_of_peer(peer, board_.slot(board_.find(peer.key).value_or(0)).key);
    next.emplace(peer, Followed{.slot = Slot(std::move(key), Slot::Role::Telemetry)});
  }
  followed_ = std::move(next);
}

void Engine::hear_peers() {
  if (const auto slot = board_.find(kPeers)) {
    write(*slot, team_());
  }
  for (auto& [peer, followed] : followed_) {
    const std::vector<PeerValue> all = peers_ ? peers_(peer) : std::vector<PeerValue>{};
    const auto newest = std::ranges::max_element(all, {}, &PeerValue::written);
    Slot& slot = followed.slot;
    if (newest == all.end()) {
      if (std::exchange(slot.value, nullptr)) {
        events_.emplace_back(KeyCleared{.key = slot.key.name});
      }
      continue;
    }
    if (newest->arrival != followed.arrival || newest->source != slot.source) {
      followed.arrival = newest->arrival;
      slot.source = newest->source;
      slot.tick = board_.tick();
    }
    if (slot.value != newest->value || slot.written != newest->written) {
      slot.value = newest->value;
      slot.written = newest->written;
      events_.emplace_back(
          KeyWritten{.key = slot.key.name, .value = slot.value, .written = slot.written});
    }
  }
}

}  // namespace poseidon
