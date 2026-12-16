#include <chrono>
#include <cstdlib>
#include <thread>

#include "poseidon/registry.hpp"

namespace {
[[noreturn]] void block() {
  for (;;) {
    std::this_thread::sleep_for(std::chrono::hours{1});
  }
}

// An action whose first tick never returns, like a driver call that blocks.
class Hang : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override { block(); }
};

// An action that runs until it is stopped, and never returns from the stop.
class Linger : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    return poseidon::Status::Running;
  }
  void on_stop(poseidon::TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { block(); }
};

// An action whose every tick takes three and a half periods.
class Slow : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    std::this_thread::sleep_for(std::chrono::milliseconds{350});
    return poseidon::Status::Running;
  }
};

// A node that cannot even be made: its constructor ends the process.
class Unmakeable : public poseidon::Condition {
 public:
  Unmakeable() { std::abort(); }
  bool evaluate(poseidon::TickContext& /*ctx*/) override { return true; }
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  // The one manifest written by hand: registry.add<Unmakeable> would make one here, at load.
  registry.add({.name = "Unmakeable",
                .kind = poseidon::Kind::Condition,
                .description = "Ends the process when it is made.",
                .ports = {},
                .make = poseidon::make<Unmakeable>});
  registry.add<Hang>("Hang", "Never returns from its first tick.");
  registry.add<Linger>("Linger", "Never returns from its stop.");
  registry.add<Slow>("Slow", "Takes 0.35 s a tick.");
}
