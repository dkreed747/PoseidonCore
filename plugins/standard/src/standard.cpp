#include "poseidon/registry.hpp"

namespace {
using poseidon::Status;

// Swaps success and failure.
class Inverter : public poseidon::Node {
 public:
  Status tick(poseidon::TickContext& ctx) override {
    switch (ctx.tick_child(0)) {
      case Status::Success:
        return Status::Failure;
      case Status::Failure:
        return Status::Success;
      case Status::Running:
        break;
    }
    return Status::Running;
  }
};
}  // namespace

// The standard decorators. Only Inverter so far: it proves the contract from outside the Core.
POSEIDON_PLUGIN(registry) {
  registry.add({.name = "Inverter",
                .kind = poseidon::Kind::Decorator,
                .description = "Swaps success and failure.",
                .ports = {},
                .make = poseidon::make<Inverter>});
}
