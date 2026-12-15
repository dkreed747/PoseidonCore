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
        key.failsafe = coerce(*key.failsafe, key.type);  // the registry checked that it fits
      }
      slots_.push_back({.key = std::move(key), .role = role, .value = {}, .written = 0, .tick = 0});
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
    slots_.push_back({.key = telemetry(name, type, "a mission's private key"),  // never ages
                      .role = Slot::Role::Private,
                      .value = {},
                      .written = 0,
                      .tick = 0});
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
    return &*slot.value;
  }
  return slot.key.failsafe ? &*slot.key.failsafe : nullptr;
}

const Value* Blackboard::get(std::string_view key) const {
  const std::optional<std::size_t> index = find(key);
  return index ? read(*index) : nullptr;
}

const Value& Blackboard::write(std::size_t index, const Value& value) {
  Slot& slot = slots_.at(index);
  std::optional<Value> typed = coerce(value, slot.key.type);
  if (!typed) {
    throw std::runtime_error("key '" + slot.key.name + "' takes a " +
                             std::string{type_name(slot.key.type)});
  }
  if (slot.role == Slot::Role::Command && slot.value && slot.tick == tick_) {
    throw std::runtime_error("command key '" + slot.key.name + "' was written twice in one tick");
  }
  slot.value = std::move(typed);
  slot.written = now_;
  slot.tick = tick_;
  return *slot.value;
}

}  // namespace poseidon
