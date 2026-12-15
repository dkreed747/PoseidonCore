#include "poseidon/registry.hpp"

namespace {
// Succeeds while `value` is at least `limit`, for example a battery level above a reserve.
class AtLeast : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override {
    return ctx.get<double>("value") >= ctx.get<double>("limit");
  }
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add(
      {.name = "AtLeast",
       .kind = poseidon::Kind::Condition,
       .description = "Succeeds while value is at least limit.",
       .ports = {poseidon::in("value", poseidon::Type::Float, "The value to check."),
                 poseidon::in("limit", poseidon::Type::Float, "The smallest passing value.")},
       .make = poseidon::make<AtLeast>});
}
