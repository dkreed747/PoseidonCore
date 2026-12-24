#include "poseidon/core/engine/failure_recorder.hpp"

#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>

namespace poseidon {
namespace {

// NOLINTNEXTLINE(misc-no-recursion)
std::size_t heap_bytes(const Value& value) {
  std::size_t bytes = 0;
  if (const auto* text = std::get_if<std::string>(&value)) {
    bytes = text->capacity();
  } else if (const auto* list = std::get_if<List>(&value)) {
    bytes = list->capacity() * sizeof(Value);
    for (const Value& item : *list) {
      bytes += heap_bytes(item);
    }
  } else if (const auto* record = std::get_if<poseidon::Record>(&value)) {
    bytes = record->capacity() * sizeof(Field);
    for (const Field& field : *record) {
      bytes += field.name.capacity() + heap_bytes(field.value);
    }
  }
  return bytes;
}

std::size_t bytes_of(const Tree& tree) {
  std::size_t bytes = sizeof(Tree) + tree.name.capacity() + tree.role.capacity() +
                      tree.hash.capacity() + (tree.nodes.capacity() * sizeof(Tree::Node));
  for (const auto& [name, value] : tree.arguments) {
    bytes += sizeof(Arguments::value_type) + name.capacity() + heap_bytes(value);
  }
  for (const Tree::Node& node : tree.nodes) {
    bytes += (node.ports.capacity() * sizeof(Tree::Bound)) +
             (node.children.capacity() * sizeof(std::size_t)) + node.path.capacity() +
             node.type.capacity();
    for (const Tree::Bound& bound : node.ports) {
      if (const auto* literal = std::get_if<Stored>(&bound)) {
        bytes += heap_bytes(literal->value());
      } else if (const auto* peer = std::get_if<PeerKey>(&bound)) {
        bytes += peer->role.capacity() + peer->key.capacity();
      }
    }
  }
  return bytes;
}

std::size_t bytes_of(const Event& event) {
  std::size_t bytes = sizeof(Event);
  if (const auto* written = std::get_if<KeyWritten>(&event)) {
    bytes += written->key.capacity() + sizeof(Stored) + heap_bytes(written->value->value());
  } else if (const auto* cleared = std::get_if<KeyCleared>(&event)) {
    bytes += cleared->key.capacity();
  } else if (const auto* fault = std::get_if<Fault>(&event)) {
    bytes += fault->what.capacity();
  } else if (const auto* visited = std::get_if<Visited>(&event)) {
    bytes += visited->by_node.capacity() / 8;
  } else if (const auto* edited = std::get_if<Edited>(&event)) {
    bytes += bytes_of(*edited->tree);
  } else if (const auto* moved = std::get_if<PhaseChanged>(&event);
             moved != nullptr && moved->took_over) {
    bytes += bytes_of(*moved->took_over);
  }
  return bytes;
}

}  // namespace

Replay::Replay(const Registry& registry) {
  const Blackboard world{registry};
  for (std::size_t index = 0; index < world.size(); ++index) {
    const Slot& slot = world.slot(index);
    keys_.emplace(slot.key.name,
                  Slot{.key = slot.key, .role = slot.role, .value = nullptr, .source = {}});
  }
}

void Replay::apply(const std::vector<Event>& events) {
  for (const Event& event : events) {
    apply(event);
  }
}

void Replay::apply(const Event& event) {
  if (const auto* written = std::get_if<KeyWritten>(&event)) {
    Slot& slot = keys_.at(written->key);
    slot.value = written->value;
    slot.written = written->written;
  } else if (const auto* cleared = std::get_if<KeyCleared>(&event)) {
    keys_.at(cleared->key).value.reset();
  } else if (const auto* changed = std::get_if<StatusChanged>(&event)) {
    status_by_node_.at(changed->node) = changed->status;
  } else if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
    if (moved->took_over) {
      take_over(moved->took_over);
    }
  } else if (const auto* edited = std::get_if<Edited>(&event)) {
    edit(edited->tree);
  }
}

void Replay::take_over(std::shared_ptr<const Tree> tree) {
  std::erase_if(keys_, [](const auto& entry) {
    return entry.first.starts_with(kPeer) || entry.second.role == Slot::Role::Private;
  });
  for (const auto& [name, type] : *tree->keys) {
    keys_.emplace(name, Slot{.key = telemetry(name, type, ""), .value = nullptr, .source = {}});
  }
  follow_peers_of(*tree);
  status_by_node_.assign(tree->nodes.size(), std::nullopt);
  tree_ = std::move(tree);
}

void Replay::edit(std::shared_ptr<const Tree> tree) {
  std::unordered_map<std::string_view, std::optional<Status>> known;
  for (std::size_t node = 0; node < tree_->nodes.size(); ++node) {
    known.emplace(tree_->nodes[node].path, status_by_node_[node]);
  }
  status_by_node_.clear();
  for (const Tree::Node& node : tree->nodes) {
    status_by_node_.push_back(known[node.path]);
  }
  follow_peers_of(*tree);
  tree_ = std::move(tree);
}

void Replay::follow_peers_of(const Tree& tree) {
  std::set<std::string, std::less<>> followed;
  for (const Tree::Node& node : tree.nodes) {
    for (const Tree::Bound& bound : node.ports) {
      if (const auto* peer = std::get_if<PeerKey>(&bound)) {
        followed.insert(peer->name());
        Key key = keys_.at(peer->key).key;
        key.name = peer->name();
        keys_.try_emplace(peer->name(), Slot{.key = std::move(key),
                                             .role = Slot::Role::Telemetry,
                                             .value = nullptr,
                                             .source = {}});
      }
    }
  }
  auto key = keys_.lower_bound(kPeer);
  while (key != keys_.end() && key->first.starts_with(kPeer)) {
    key = followed.contains(key->first) ? std::next(key) : keys_.erase(key);
  }
}

void FailureRecorder::record(double now, const std::vector<Event>& events) {
  FailureRecord::Tick tick{.now = now, .events = {}};
  tick.events.reserve(events.size());
  for (const Event& event : events) {
    if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
      keep(std::exchange(tick, {.now = now, .events = {}}));
      if (moved->from == Phase::Mission && moved->cause == Cause::Failed) {
        freeze();
      }
      forget_all();
      mission_flies_ = moved->to == Phase::Mission;
    }
    tick.bytes += bytes_of(event);
    tick.events.push_back(event);
  }
  keep(std::move(tick));
  if (!mission_flies_) {
    forget_all();
  }
}

void FailureRecorder::keep(FailureRecord::Tick tick) {
  bytes_ += tick.bytes;
  ticks_.push_back(std::move(tick));
  while (ticks_.size() > kMostTicks || (bytes_ > most_bytes_ && ticks_.size() > 1)) {
    forget_oldest();
  }
}

void FailureRecorder::freeze() {
  last_failure_ = std::make_shared<const FailureRecord>(before_first_tick_, std::move(ticks_));
  ticks_.clear();
  bytes_ = 0;
  for (const FailureRecord::Tick& tick : last_failure_->ticks) {
    before_first_tick_.apply(tick.events);
  }
}

void FailureRecorder::forget_oldest() {
  before_first_tick_.apply(ticks_.front().events);
  bytes_ -= ticks_.front().bytes;
  ticks_.pop_front();
}

void FailureRecorder::forget_all() {
  while (!ticks_.empty()) {
    forget_oldest();
  }
}

}  // namespace poseidon
