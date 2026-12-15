#include <chrono>
#include <thread>

#include "poseidon/registry.hpp"

namespace {
// An action whose first tick never returns, like a driver call that blocks.
class Hang : public poseidon::Action {
 public:
  poseidon::Status on_start(poseidon::TickContext& ctx) override { return on_tick(ctx); }
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::hours{1});
    }
  }
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add({.name = "Hang",
                .kind = poseidon::Kind::Action,
                .description = "Never returns from its first tick.",
                .ports = {},
                .make = poseidon::make<Hang>});
}
