#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/value.hpp"

namespace poseidon {

// A world-scope key that platform I/O provides (telemetry) or consumes (command).
struct Key {
  std::string name;  // e.g. "nav.position"
  Type type;
  std::string description;  // meaning and units
  // Commands only. An unwritten command holds its last value for grace_s seconds, then becomes
  // the failsafe. No failsafe means hold forever.
  double grace_s = 0;
  std::optional<Value> failsafe;
};

inline Key telemetry(std::string name, Type type, std::string description) {
  return {.name = std::move(name),
          .type = type,
          .description = std::move(description),
          .grace_s = 0,
          .failsafe = std::nullopt};
}
inline Key command(std::string name, Type type, std::string description, double grace_s,
                   std::optional<Value> failsafe) {
  return {.name = std::move(name),
          .type = type,
          .description = std::move(description),
          .grace_s = grace_s,
          .failsafe = std::move(failsafe)};
}

// Where telemetry goes. Safe to call from any thread: samples are latched at the next tick.
class Ingest {
 public:
  virtual ~Ingest() = default;
  virtual void push(std::string_view key, Value value) = 0;
};

// What the tree commanded this tick, after grace periods and failsafes.
class Commands {
 public:
  virtual ~Commands() = default;
  // Null until the key has a value: never written and no failsafe yet.
  [[nodiscard]] virtual const Value* get(std::string_view key) const = 0;
  [[nodiscard]] virtual double now() const = 0;
};

// Per-instance configuration from the Core's config file.
using Settings = std::map<std::string, Value, std::less<>>;

// The platform side of the Core: an input, an output, or both. An input keeps the Ingest it was
// made with and pushes from its own thread. An output overrides send, called after every tick
// on the tick thread.
class Io {
 public:
  virtual ~Io() = default;
  virtual void send(const Commands& /*commands*/) {}
};

}  // namespace poseidon
