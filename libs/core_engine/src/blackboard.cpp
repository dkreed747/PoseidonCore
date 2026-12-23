#include "poseidon/core/engine/blackboard.hpp"

#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace poseidon {

std::vector<DeclaredKey> declared_keys(const Registry& registry) {
  std::vector<DeclaredKey> world;
  for (const IoManifest& manifest : registry.ios()) {
    for (const Key& key : manifest.telemetry) {
      world.push_back({.io = &manifest, .key = &key, .role = Slot::Role::Telemetry});
    }
    for (const Key& key : manifest.commands) {
      world.push_back({.io = &manifest, .key = &key, .role = Slot::Role::Command});
    }
  }
  return world;
}

Blackboard::Blackboard(const Registry& registry) {
  const std::vector<DeclaredKey> world = declared_keys(registry);
  for (const DeclaredKey& declared : world) {
    const auto [found, fresh] = index_.emplace(declared.key->name, slots_.size());
    if (!fresh) {
      throw std::invalid_argument(
          std::format("Io '{}' and Io '{}' both declare '{}', so only one of them can run. Name "
                      "that one, and not the other, in the platform file",
                      world[found->second].io->name, declared.io->name, declared.key->name));
    }
    slots_.emplace_back(*declared.key, declared.role);
  }
}

std::vector<Latest> Blackboard::world_in_order_of_declared_keys() const {
  std::vector<Latest> world;
  world.reserve(slots_.size());
  for (const Slot& slot : slots_) {
    if (slot.role == Slot::Role::Private) {
      break;
    }
    const Reading now = slot.read(now_);
    world.push_back({.in_force = now.stored != nullptr ? slot.value : nullptr, .age = now.age});
  }
  return world;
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

Reading Slot::read(double now) const {
  Reading last{.key = &key};
  if (value) {
    last.age = now - written;
    last.tick = tick;
    if (last.age <= key.max_age_s) {
      last.stored = value.get();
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
