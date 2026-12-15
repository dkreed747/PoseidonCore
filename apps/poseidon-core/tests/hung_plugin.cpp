#include <chrono>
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
  poseidon::Status on_start(poseidon::TickContext& ctx) override { return on_tick(ctx); }
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override { block(); }
};

// An action that runs until it is stopped, and never returns from the stop.
class Linger : public poseidon::Action {
 public:
  poseidon::Status on_start(poseidon::TickContext& ctx) override { return on_tick(ctx); }
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    return poseidon::Status::Running;
  }
  void on_stop(poseidon::TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { block(); }
};

// An action whose every tick takes three and a half periods.
class Slow : public poseidon::Action {
 public:
  poseidon::Status on_start(poseidon::TickContext& ctx) override { return on_tick(ctx); }
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    std::this_thread::sleep_for(std::chrono::milliseconds{350});
    return poseidon::Status::Running;
  }
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add({.name = "Hang",
                .kind = poseidon::Kind::Action,
                .description = "Never returns from its first tick.",
                .ports = {},
                .make = poseidon::make<Hang>});
  registry.add({.name = "Linger",
                .kind = poseidon::Kind::Action,
                .description = "Never returns from its stop.",
                .ports = {},
                .make = poseidon::make<Linger>});
  registry.add({.name = "Slow",
                .kind = poseidon::Kind::Action,
                .description = "Takes 0.35 s a tick.",
                .ports = {},
                .make = poseidon::make<Slow>});
}
