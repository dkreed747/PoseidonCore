#include <cmath>
#include <string_view>

#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

// The depth's guard, for an underwater vehicle: a plugin of its own, because a surface vehicle
// reports no depth.
namespace {
using poseidon::In;
using poseidon::Ref;

std::string_view band(const poseidon::Value& value) {
  const auto [shallowest, deepest] = from_value<uuv::DepthBand>(value);
  if (!shallowest && !deepest) {
    return "a band with a shallowest or a deepest depth";
  }
  for (const double end : {shallowest.value_or(0), deepest.value_or(0)}) {
    if (!std::isfinite(end)) {
      return "a band in real numbers";
    }
    if (end < 0) {
      return "a band at or below the surface: depth is positive down";
    }
  }
  return !shallowest || !deepest || *shallowest < *deepest
             ? ""
             : "a band whose shallowest depth is less than its deepest";
}
std::string_view real(const poseidon::Value& value) {
  return std::isfinite(std::get<double>(value)) ? "" : "a real number";
}

// A depth that nobody reports fails it too, with a fault.
class InsideDepthBand : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override {
    const auto& [shallowest, deepest] = band_(ctx);
    const double depth = depth_(ctx);
    return depth >= shallowest.value_or(depth) && depth <= deepest.value_or(depth);
  }

 private:
  In<uuv::DepthBand> band_{
      this, "band", "The shallowest and the deepest it may be, metres. One may be left out", band};
  In<double> depth_{this, "depth", "How deep the vehicle is, metres", Ref{"nav.depth"}, real};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<InsideDepthBand>("InsideDepthBand",
                                "Holds while the vehicle is no shallower and no deeper than a "
                                "band allows. Fails if nobody reports the depth. Put it first in a "
                                "Sequence with memory: false, or it is asked only once. A vehicle "
                                "at the surface is outside a band with a shallowest: dive before "
                                "that Sequence, and come up after it.");
}
