#include <cmath>
#include <format>
#include <stdexcept>
#include <string_view>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

// The payload, for every vehicle at sea: a plugin of its own, because the behaviors that drive are
// built with the UUV's depth and this needs none.
namespace {
using poseidon::In;
using poseidon::Out;
using poseidon::Ref;
using poseidon::Status;
using poseidon::TickContext;

std::string_view above_zero(const poseidon::Value& value) {
  const double number = std::get<double>(value);
  return std::isfinite(number) && number > 0 ? "" : "a number above zero";
}

// Holds the payload on for as long as it runs, beside the behavior that drives:
//   type: Parallel
//   ports: { successes: 1 }  # the leg ends when the vehicle is there
//   children:
//     - type: RunPayload
//     - type: MoveToWaypoint
//       ports: { target: { north: 15, east: 73 }, depth: 5 }
// Never finishes, and writes nothing when it stops: a command nobody writes goes off by itself.
// Fails once the platform has not reported the payload on for `within` seconds, whether it never
// came on or went off again.
class RunPayload : public poseidon::Action {
 public:
  Status on_start(TickContext& ctx) override {
    last_on_ = ctx.now();
    return on_tick(ctx);
  }
  Status on_tick(TickContext& ctx) override {
    const double within = within_(ctx);
    if (active_(ctx)) {
      last_on_ = ctx.now();
    } else if (ctx.now() - last_on_ > within) {
      throw std::runtime_error(std::format("the payload was not on for {} s", within));
    }
    enable_.set(ctx, true);
    return Status::Running;
  }

 private:
  In<double> within_{this, "within", "How long the payload may take to come on, seconds", 5.0,
                     above_zero};
  In<bool> active_{this, "active", "The payload is on", Ref{"payload.active"}};
  Out<bool> enable_{this, "enable", "Turns the payload on", Ref{"payload.enable"}};
  double last_on_ = 0;  // when the payload was last seen on, or this started
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<RunPayload>("RunPayload",
                           "Holds the payload on while it runs. Fails if it does not come on.");
}
