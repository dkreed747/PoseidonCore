#include "poseidon/core/engine/blackboard.hpp"

#include <stdexcept>
#include <utility>

namespace poseidon {

Blackboard::Blackboard(const Registry& registry) {
  const auto add = [this](const std::vector<Key>& keys, Slot::Role role) {
    for (const Key& key : keys) {
      if (!index_.emplace(key.name, slots_.size()).second) {
        throw std::invalid_argument("world key '" + key.name + "' is declared twice");
      }
      Slot& slot = slots_.emplace_back(key, role);
      if (key.failsafe) {
        slot.failsafe.emplace(coerce(*key.failsafe, key.type).value());  // the registry checked it
      }
    }
  };
  for (const IoManifest& manifest : registry.ios()) {
    add(manifest.telemetry, Slot::Role::Telemetry);
    add(manifest.commands, Slot::Role::Command);
  }
}

bool Blackboard::open(const std::map<std::string, Type, std::less<>>& keys) {
  while (!slots_.empty() && slots_.back().role == Slot::Role::Private) {
    index_.erase(slots_.back().key.name);
    slots_.pop_back();
  }
  bool fresh = true;
  for (const auto& [name, type] : keys) {
    if (!index_.emplace(name, slots_.size()).second) {
      fresh = false;
      continue;
    }
    slots_.emplace_back(telemetry(name, type, "a mission's private key"), Slot::Role::Private);
  }
  return fresh;
}

std::optional<std::size_t> Blackboard::find(std::string_view name) const {
  const auto found = index_.find(name);
  return found == index_.end() ? std::nullopt : std::optional{found->second};
}

Reading Blackboard::read(std::size_t index) const {
  const Slot& slot = slots_.at(index);
  Reading last{.key = &slot.key};
  if (slot.value) {
    last.age = now_ - slot.written;
    last.tick = slot.tick;
    if (last.age <= slot.key.max_age_s) {
      last.stored = slot.value.get();
      return last;
    }
  }
  return slot.failsafe ? Reading{.stored = &*slot.failsafe, .key = &slot.key} : last;
}

const Value* Blackboard::get(std::string_view key) const {
  const std::optional<std::size_t> index = find(key);
  const Stored* stored = index ? read(*index).stored : nullptr;
  return stored != nullptr ? &stored->value() : nullptr;
}

void Blackboard::advance(double now) {
  now_ = now;
  ++tick_;
  replaced_.clear();
#ifndef NDEBUG
  // A value that is not written again would keep its address, and a node that wrongly keeps a
  // reference would pass its tests. In a debug build it moves, so AddressSanitizer finds the node.
  for (Slot& slot : slots_) {
    if (slot.value) {
      slot.value = std::make_shared<const Stored>(slot.value->value());
    }
  }
#endif
}

std::shared_ptr<const Stored> Blackboard::write(std::size_t index, Value value,
                                                std::optional<Id> source) {
  Slot& slot = slots_.at(index);
  auto typed = coerce(std::move(value), slot.key.type);
  if (!typed) {
    throw std::runtime_error("key '" + slot.key.name + "' " + typed.error());
  }
  if (slot.role == Slot::Role::Command && slot.value && slot.tick == tick_) {
    throw std::runtime_error("command key '" + slot.key.name + "' was written twice in one tick");
  }
  if (slot.value) {
    replaced_.push_back(std::move(slot.value));
  }
  slot.value = std::make_shared<const Stored>(*std::move(typed));
  slot.written = now_;
  slot.tick = tick_;
  slot.source = source;
  return slot.value;
}

}  // namespace poseidon
