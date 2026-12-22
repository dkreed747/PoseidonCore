#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// Who this Core is on the network.
struct Identity {
  std::string id;  // a UUID as text, 8-4-4-4-12 lowercase hexadecimal digits
  std::string name;
};

// The Core's API on Zenoh, under poseidon/<id>/v1: the catalog, the mission library, reading
// and editing a mission, start, stop and state as queries, and the summary and the change events as
// publications. An edit of the running mission is live. One client at a time can hold control:
// then only it starts and edits, and anyone stops. triton.proto has the keys. It has a thread of
// its own, which parses, checks, compiles and answers. What a request asks of the engine waits for
// apply. Every call here is for the tick thread.
class Api {
 public:
  // Opens the Zenoh session, with the configuration file $ZENOH_CONFIG names if it is set. The
  // registry and the library must outlive the Api. `fallback` is the engine's fallback tree.
  // `watchdog_seconds` is how long the watchdog waits: a client that stops reading its replies may
  // hold them up for half of that, and then loses its link.
  // The thread calls `beat` again and again for as long as it is not stuck, ten times a second at
  // the least when it has nothing to do.
  // Throws std::invalid_argument on an id that is not a UUID, and what Zenoh throws.
  Api(const Registry& registry, MissionLibrary& library, const Identity& identity,
      const Tree& fallback, double watchdog_seconds, std::function<void()> beat);
  Api(const Api&) = delete;
  Api& operator=(const Api&) = delete;
  Api(Api&&) = delete;
  Api& operator=(Api&&) = delete;
  ~Api();

  // Applies the commands that wait, a stop first. Call before each tick.
  void apply(Engine& engine);
  // Answers those commands and publishes what the tick did: its result, the events its sink was
  // given, and whether the engine is still active. Call after each tick.
  void publish(double now, std::optional<Status> result, const std::vector<Event>& events,
               bool active);
  // The name of the mission last started, empty if none was since the Core started.
  [[nodiscard]] std::string mission() const;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace poseidon
