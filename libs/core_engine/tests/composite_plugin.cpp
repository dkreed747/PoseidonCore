#include "poseidon/registry.hpp"

namespace {
struct Shuffle : poseidon::Decorator {
  poseidon::Status tick(poseidon::TickContext& ctx) override { return ctx.tick_child(); }
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add({.name = "Shuffle",
                .kind = poseidon::Kind::Composite,
                .description = "",
                .ports = {},
                .make = poseidon::make<Shuffle>});
}
