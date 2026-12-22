#pragma once

#include "marine/platform.hpp"

// The UUV domain: what an underwater vehicle has besides the marine domain's keys, which is depth.
// Metres, positive down, and 0 is the surface.
namespace uuv {

// How deep the vehicle is, and the setpoint. While nobody commands a depth, an Io goes to
// one that is safe, which it chooses: `sim` and `holoocean` surface.
inline marine::Keys depth() {
  return {.telemetry = {poseidon::telemetry("nav.depth", poseidon::Type::Float,
                                            "Metres, 0 is the surface", marine::kMaxAge)},
          .commands = {poseidon::command("autopilot.depth", poseidon::Type::Float,
                                         "Metres, 0 is the surface", marine::kMaxAge)}};
}

// Every service at once, for an Io that is the whole platform of an underwater vehicle.
inline marine::Keys platform() { return marine::platform() + depth(); }

}  // namespace uuv
