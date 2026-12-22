#include <cmath>
#include <format>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

// The payload, for every vehicle at sea: a plugin of its own, because the behaviors that drive are
// built once for each kind of vehicle and this knows no depth.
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

// Holds the payload on for as long as it runs, beside the behavior that drives: docs/platform.md.
// Never finishes, and writes nothing when it stops: a command nobody writes goes off by itself.
// A payload that reports nothing counts as off, so one that is silent until it has power can come
// on.
class RunPayload : public poseidon::Action {
 public:
  Status on_start(TickContext& ctx) override {
    last_on_ = ctx.now();
    return on_tick(ctx);
  }
  Status on_tick(TickContext& ctx) override {
    const double within = within_(ctx);
    if (active_(ctx).value_or(false)) {
      last_on_ = ctx.now();
    } else if (ctx.now() - last_on_ > within) {
      throw std::runtime_error(std::format("the payload has been off for {} s", within));
    }
    enable_.set(ctx, true);
    return Status::Running;
  }

 private:
  In<double> within_{this, "within", "How long the payload may be off before this fails, seconds",
                     5.0, above_zero};
  In<std::optional<bool>> active_{this, "active", "The payload is on", Ref{"payload.active"}};
  Out<bool> enable_{this, "enable", "Turns the payload on", Ref{"payload.enable"}};
  double last_on_ = 0;  // when the payload was last seen on, or this started
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<RunPayload>(
      "RunPayload",
      "Holds the payload on for as long as it runs, and never finishes: put it "
      "in a Parallel with successes: 1 and failures: 1, before the behavior "
      "that drives. Fails once the payload has been off for too long.");
}
