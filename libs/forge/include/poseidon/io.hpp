#pragma once

#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/value.hpp"

namespace poseidon {

// How the name of another robot's key starts in a mission: `$peer.<role>.<key>`. No Io, mission or
// subtree can give a key of its own such a name.
inline constexpr std::string_view kPeer = "peer.";

// A world-scope key that platform I/O provides (telemetry) or consumes (command).
struct Key {
  std::string name;  // e.g. "example.position"
  Type type;
  std::string description;  // meaning and units
  // How long a value stays in force after it was written. An older one reads as unset. A command
  // needs an end, or a tree that has stopped writing it would go on commanding.
  double max_age_s = std::numeric_limits<double>::infinity();
  // Set by `shared`: the other robots of the team get its values, and there each stays in force for
  // so long. A mission there reads the newest one of the robot with a role as
  // `$peer.<role>.<name>`, where the Core has a shared key of that name too.
  std::optional<double> shared_max_age_s = std::nullopt;
};

// The key, for the other robots too: `shared(telemetry("example.position", ...), 60)`. The max age
// is the one it has there, in seconds, and is mostly far longer than the key's own.
// Take a time in which a few values come over your slowest link, as some frames are lost and some
// have no room for the key, and no longer than an old value is of use. A frame comes about every
// 0.5 s by radio and every 10 s by sound, so 60 does for both. A node that wants a younger value
// asks its port for the `sample`, which has the true age.
// Give a key the same one on each robot: the robot that sends stops at its own, and the one that
// reads goes by its own.
inline Key shared(Key key, double max_age_s) {
  key.shared_max_age_s = max_age_s;
  return key;
}

inline Key telemetry(std::string name, Type type, std::string description,
                     double max_age_s = std::numeric_limits<double>::infinity()) {
  return {.name = std::move(name),
          .type = std::move(type),
          .description = std::move(description),
          .max_age_s = max_age_s};
}
inline Key command(std::string name, Type type, std::string description, double max_age_s) {
  return {.name = std::move(name),
          .type = std::move(type),
          .description = std::move(description),
          .max_age_s = max_age_s};
}

// Where telemetry goes. Safe to call from any thread: samples are latched at the next tick. It
// takes only the telemetry that the Io declares: any other key is a fault, and its value is
// dropped.
class Ingest {
 public:
  virtual ~Ingest() = default;
  virtual void push(std::string_view key, Value value) = 0;
};

// What the tree commands now. A command is released once nothing has written it for its max age,
// and once the node that wrote it is stopped, such as by a branch that takes over.
// All of them are when a mission fails, before the fallback tree gives its own, and when nothing
// flies any more.
class Commands {
 public:
  virtual ~Commands() = default;
  // Null while nobody commands it, which is so in every idle tick: test it before each use. For an
  // Io that must tell the two apart. Any other uses value_or.
  [[nodiscard]] virtual const Value* get(std::string_view key) const = 0;
  // What is commanded, as plain C++, or `safe` while nobody commands it. `safe` has the key's type:
  // for a float, 0.0 and not 0.
  //   motor_.run(commands.value_or("example.speed", 0.0));
  template <class T>
  [[nodiscard]] T value_or(std::string_view key, T safe) const {
    const Value* value = get(key);
    return value != nullptr ? from_value<T>(*value) : safe;
  }
  [[nodiscard]] virtual double now() const = 0;
};

// Per-instance configuration from the Core's config file.
using Settings = std::map<std::string, Value, std::less<>>;

// The platform side of the Core: an input, an output, or both. An input keeps the Ingest it was
// made with and pushes from its own thread. An output overrides send, called after every tick
// on the tick thread.
// An output decides what is safe for each of its commands while nobody commands it, and send does
// that: a thruster stops, a payload goes off. Behaviors rely on it. To stop, they stop writing. A
// throw from send is a fault, and the other Ios still have theirs called.
// A key holds one value, the latest: of two pushes between two ticks, the first is lost. An Io
// whose readers need every sample gives them a key that is a list, and in send pushes what came in
// since the last tick, as "Every sample" shows on the site.
class Io {
 public:
  virtual ~Io() = default;
  virtual void send(const Commands& /*commands*/) {}
};

}  // namespace poseidon
