#include "poseidon/core/engine/blackboard.hpp"

#include <stdexcept>
#include <utility>

namespace poseidon {

Blackboard::Blackboard(const Registry& registry) {
  const auto add = [this](const std::vector<Key>& keys, Slot::Role role) {
    for (Key key : keys) {
      if (!index_.emplace(key.name, slots_.size()).second) {
        throw std::invalid_argument("world key '" + key.name + "' is declared twice");
      }
      if (key.failsafe) {
        key.failsafe = coerce(*key.failsafe, key.type).value();  // the registry checked it fits
      }
      slots_.emplace_back(std::move(key), role);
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

const Value* Blackboard::read(std::size_t index) const {
  const Slot& slot = slots_.at(index);
  if (slot.value && now_ - slot.written <= slot.key.max_age_s) {
    return &slot.value->value;
  }
  return slot.key.failsafe ? &*slot.key.failsafe : nullptr;
}

const Value* Blackboard::get(std::string_view key) const {
  const std::optional<std::size_t> index = find(key);
  return index ? read(*index) : nullptr;
}

std::shared_ptr<const Stored> Blackboard::write(std::size_t index, Value value) {
  Slot& slot = slots_.at(index);
  if (!settled(value, slot.key.type)) {
    auto typed = coerce(value, slot.key.type);
    if (!typed) {
      throw std::runtime_error("key '" + slot.key.name + "' " + typed.error());
    }
    value = *std::move(typed);
  }
  if (slot.role == Slot::Role::Command && slot.value && slot.tick == tick_) {
    throw std::runtime_error("command key '" + slot.key.name + "' was written twice in one tick");
  }
  if (slot.value) {
    retired_.push_back(std::move(slot.value));
  }
  slot.value = std::make_shared<const Stored>(std::move(value), Conversions{});
  slot.written = now_;
  slot.tick = tick_;
  return slot.value;
}

}  // namespace poseidon
