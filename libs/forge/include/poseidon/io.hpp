#pragma once

#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/value.hpp"

namespace poseidon {

// A world-scope key that platform I/O provides (telemetry) or consumes (command).
struct Key {
  std::string name;  // e.g. "example.position"
  Type type;
  std::string description;  // meaning and units
  // How long a value stays in force after it was written. Older telemetry reads as unset. An
  // older command becomes the failsafe, or unset when there is none.
  double max_age_s = std::numeric_limits<double>::infinity();
  std::optional<Value> failsafe;  // commands only
};

inline Key telemetry(std::string name, Type type, std::string description,
                     double max_age_s = std::numeric_limits<double>::infinity()) {
  return {.name = std::move(name),
          .type = std::move(type),
          .description = std::move(description),
          .max_age_s = max_age_s,
          .failsafe = std::nullopt};
}
inline Key command(std::string name, Type type, std::string description, double max_age_s,
                   std::optional<Value> failsafe) {
  return {.name = std::move(name),
          .type = std::move(type),
          .description = std::move(description),
          .max_age_s = max_age_s,
          .failsafe = std::move(failsafe)};
}

// Where telemetry goes. Safe to call from any thread: samples are latched at the next tick.
class Ingest {
 public:
  virtual ~Ingest() = default;
  virtual void push(std::string_view key, Value value) = 0;
};

// What the tree commanded this tick, after ageing and failsafes.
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
// A key holds one value, the latest: of two pushes between two ticks, the first is lost. An Io
// whose readers need every sample gives them a key that is a list, and in send pushes what came in
// since the last tick, as "Every sample" shows on the site.
class Io {
 public:
  virtual ~Io() = default;
  virtual void send(const Commands& /*commands*/) {}
};

}  // namespace poseidon
