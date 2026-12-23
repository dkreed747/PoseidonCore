#include <string_view>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

// The battery's guard, for every vehicle at sea: a plugin of its own, as the payload's is.
namespace {
using poseidon::In;
using poseidon::Ref;

std::string_view fraction(const poseidon::Value& value) {
  const double number = std::get<double>(value);
  return number >= 0 && number <= 1 ? "" : "from 0 to 1";
}

// A battery that nobody reports fails it too, with a fault, and so does one above 1: in percent it
// would be above any reserve until it is flat. Whether the platform follows the mission is not its
// question.
class BatteryAboveReserve : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return battery_(ctx) > reserve_(ctx); }

 private:
  In<double> reserve_{this, "reserve", "Charge to keep, 0 to 1", fraction};
  In<double> battery_{this, "battery", "Charge left, 0 to 1", Ref{"engineering.battery"}, fraction};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<BatteryAboveReserve>(
      "BatteryAboveReserve",
      "Holds while more than a reserve of the battery is left. Fails if nobody reports the "
      "battery. Put it first in a Sequence with memory: false, or it is asked only once.");
}
