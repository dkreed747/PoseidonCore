#include <cmath>
#include <string_view>

#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

// The depth's guard, for an underwater vehicle: a plugin of its own, because a surface vehicle
// reports no depth.
namespace {
using poseidon::In;
using poseidon::Ref;

// An end of a band, and what to say of one that cannot be meant.
struct End {
  double depth;
  std::string_view unreal;
  std::string_view above;
};

std::string_view band(const poseidon::Value& value) {
  const auto [shallowest, deepest] = from_value<uuv::DepthBand>(value);
  if (!shallowest && !deepest) {
    return "a band with a shallowest or a deepest depth";
  }
  for (const End& end :
       {End{.depth = shallowest.value_or(0),
            .unreal = "a band whose 'shallowest' is a real number",
            .above = "a band whose 'shallowest' is 0 or more: depth is positive down"},
        End{.depth = deepest.value_or(0),
            .unreal = "a band whose 'deepest' is a real number",
            .above = "a band whose 'deepest' is 0 or more: depth is positive down"}}) {
    if (!std::isfinite(end.depth)) {
      return end.unreal;
    }
    if (end.depth < 0) {
      return end.above;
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
  registry.add<InsideDepthBand>(
      "InsideDepthBand",
      "Holds while the vehicle is no shallower and no deeper than a "
      "band allows. Fails if nobody reports the depth. Put it first in a "
      "Sequence with memory: false, or it is asked only once. A vehicle "
      "at the surface is outside a band with a shallowest, and on a wave "
      "also with one of 0: dive before that Sequence, and come up after it.");
}
