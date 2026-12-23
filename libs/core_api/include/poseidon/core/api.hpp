#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "poseidon/core/authority.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// Who this Core is on the network.
struct Identity {
  std::string id;    // a UUID as text, 8-4-4-4-12 lowercase hexadecimal digits
  std::string name;  // UTF-8 text of 1 to 64 bytes, without control characters
};

// The Core's API on Zenoh, under poseidon/<id>/v1: the catalog, the mission library, reading
// and editing a mission, start, stop and state as queries, and the summary and the change events as
// publications. An edit of the running mission is live. One principal at a time holds control:
// only it starts, edits and saves, and anyone stops. triton.proto has the keys. It has a thread of
// its own, which parses, checks, compiles and answers. What a request asks of the engine waits for
// apply. Every call here is for the tick thread.
class Api {
 public:
  // Opens the Zenoh session, with the configuration file $ZENOH_CONFIG names if it is set. The
  // registry and the library must outlive the Api. `roster` says who may command: nobody, if it is
  // empty. `fallback` is the engine's fallback tree.
  // `watchdog_seconds` is how long the watchdog waits: a client that stops reading its replies may
  // hold them up for half of that, and then loses its link.
  // The thread calls `beat` again and again for as long as it is not stuck, ten times a second at
  // the least when it has nothing to do.
  // It calls `recorded` before it answers a start or a stop. That returns once the restart record
  // says what the last tick left flying, or has failed to.
  // Throws std::invalid_argument on an id or a name that Identity does not allow, and what Zenoh
  // throws.
  Api(const Registry& registry, MissionLibrary& library, const Identity& identity, Roster roster,
      const Tree& fallback, double watchdog_seconds, std::function<void()> beat,
      std::function<void()> recorded);
  Api(const Api&) = delete;
  Api& operator=(const Api&) = delete;
  Api(Api&&) = delete;
  Api& operator=(Api&&) = delete;
  ~Api();

  // Tells every client that asks how the mission stands what a restart of the Core interrupted and
  // what comes of it, until a mission starts. `waits`: the fallback tree has yet to fly, so a stop
  // has something to stop. Call before `publish` in the same tick.
  void set_restart_note(std::string note, bool waits);
  // Applies the commands that wait, a stop first. Returns whether there was a stop, also one that
  // found nothing to stop. Call before each tick.
  bool apply(Engine& engine);
  // Answers those commands and publishes what the tick did, by the events the engine's sink was
  // given. Call after each tick, once the restart record has been told what flies. Before the first
  // call the Core answers only who it is.
  void publish(double now, const std::vector<Event>& events);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace poseidon
