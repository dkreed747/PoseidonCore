#pragma once

#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "poseidon/core/authority.hpp"
#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

struct Identity {
  std::string id;
  std::string name;
};

struct Fallback {
  TreeDef def;
  Tree tree;
};

class Api {
 public:
  Api(const Registry& registry, MissionLibrary& library, const Library& hand_written,
      const Identity& identity, Roster roster, const Fallback& fallback, double watchdog_seconds,
      std::function<void()> beat, std::function<void()> recorded, const Mission& interrupted,
      const std::expected<Progress, std::string>& left_at);
  Api(const Api&) = delete;
  Api& operator=(const Api&) = delete;
  Api(Api&&) = delete;
  Api& operator=(Api&&) = delete;
  ~Api();

  std::string resume(Engine& engine, const Progress& from, int restarts);
  [[nodiscard]] const std::expected<std::uint32_t, std::string>& flew() const;
  void set_restart_note(std::string note);
  void apply(Engine& engine);
  [[nodiscard]] const std::string& holder() const;
  void publish(double now, const std::vector<Event>& events,
               std::vector<Latest> world_in_order_of_declared_keys);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace poseidon
