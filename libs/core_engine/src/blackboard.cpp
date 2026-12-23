#include "poseidon/core/engine/blackboard.hpp"

#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace poseidon {

Blackboard::Blackboard(const Registry& registry) {
  std::vector<std::string_view> declared_by;
  const auto add = [&](std::string_view name, const std::vector<Key>& keys, Slot::Role role) {
    for (const Key& key : keys) {
      const auto [found, fresh] = index_.emplace(key.name, slots_.size());
      if (!fresh) {
        throw std::invalid_argument(
            std::format("Io '{}' and Io '{}' both declare '{}', so only one of them can run. Name "
                        "that one, and not the other, in the platform file",
                        declared_by[found->second], name, key.name));
      }
      slots_.emplace_back(key, role);
      declared_by.push_back(name);
    }
  };
  for (const IoManifest& manifest : registry.ios()) {
    add(manifest.name, manifest.telemetry, Slot::Role::Telemetry);
    add(manifest.name, manifest.commands, Slot::Role::Command);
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
    }
  }
  return last;
}

const Value* Blackboard::get(std::string_view key) const {
  const std::optional<std::size_t> index = find(key);
  const Stored* stored = index ? read(*index).stored : nullptr;
  return stored != nullptr ? &stored->value() : nullptr;
}

void Blackboard::release() {
  for (Slot& slot : slots_) {
    if (slot.role == Slot::Role::Command) {
      slot.value.reset();
    }
  }
}

void Blackboard::advance(double now) {
  now_ = now;
  ++tick_;
  replaced_.clear();
#ifndef NDEBUG
  for (Slot& slot : slots_) {
    if (slot.value) {
      auto moved_so_asan_catches_kept_references =
          std::make_shared<const Stored>(slot.value->value());
      slot.value = std::move(moved_so_asan_catches_kept_references);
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
