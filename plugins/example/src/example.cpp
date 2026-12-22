#include <algorithm>

#include "poseidon/registry.hpp"

namespace {
using poseidon::In;
using poseidon::Out;

// docs: condition
// Succeeds while `value` is at least `limit`, for example a battery level above a reserve.
class AtLeast : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return value_(ctx) >= limit_(ctx); }

 private:
  In<double> value_{this, "value", "The value to check."};
  In<double> limit_{this, "limit", "The smallest passing value."};
};
// docs: end condition

// docs: struct
// A port carries a struct of your own once one line gives it a Poseidon name.
struct Band {
  double low = 0;
  double high = 0;
};
POSEIDON_STRUCT(Band, "example.Band", low, high)

// Succeeds while `value` is inside `band`, and says by how much.
class Within : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override {
    const Band& band = band_(ctx);  // lent until the tick ends
    const double value = value_(ctx);
    margin_.set(ctx, std::min(value - band.low, band.high - value));
    return band.low <= value && value <= band.high;
  }

 private:
  In<double> value_{this, "value", "The value to check."};
  In<Band> band_{this, "band", "Where it must stay.", Band{.low = 0, .high = 1}};  // a default
  Out<double> margin_{this, "margin", "How far inside the band. Negative outside it."};
};
// docs: end struct

// docs: register
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<AtLeast>("AtLeast", "Succeeds while value is at least limit.");
  registry.add<Within>("Within", "Succeeds while value is inside band.");
}
// docs: end register
