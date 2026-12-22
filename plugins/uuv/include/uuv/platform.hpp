#pragma once

#include <optional>

#include "marine/platform.hpp"

// The UUV domain: what an underwater vehicle has besides the marine domain's keys, which is depth.
// Metres, positive down, and 0 is the surface.
namespace uuv {

// How deep the vehicle is, and the setpoint. While nobody commands a depth, an Io goes to
// one that is safe, which it chooses.
inline marine::Keys depth() {
  return {.telemetry = {poseidon::telemetry("nav.depth", poseidon::Type::Float,
                                            "Metres, 0 is the surface", marine::kMaxAge)},
          .commands = {poseidon::command("autopilot.depth", poseidon::Type::Float,
                                         "Metres, 0 is the surface", marine::kMaxAge)}};
}

// The depths a vehicle may be at, in metres, both ends included. An end left out sets no limit.
struct DepthBand {
  std::optional<double> shallowest;
  std::optional<double> deepest;
  bool operator==(const DepthBand&) const = default;
};
POSEIDON_STRUCT(DepthBand, "uuv.DepthBand", shallowest, deepest)

// Every service at once, for an Io that is the whole platform of an underwater vehicle.
inline marine::Keys platform() { return marine::platform() + depth(); }

}  // namespace uuv
