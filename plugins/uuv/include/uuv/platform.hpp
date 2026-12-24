#pragma once

#include <optional>

#include "marine/platform.hpp"

namespace uuv {

inline marine::Keys depth() {
  return {.telemetry = {poseidon::telemetry("nav.depth", poseidon::Type::Float,
                                            "Metres, 0 is the surface", marine::kMaxAge),
                        poseidon::telemetry("nav.altitude", poseidon::Type::Float,
                                            "Metres above the seabed", marine::kMaxAge)},
          .commands = {poseidon::command("autopilot.depth", poseidon::Type::Float,
                                         "Metres, 0 is the surface", marine::kMaxAge)}};
}

struct DepthBand {
  std::optional<double> shallowest;
  std::optional<double> deepest;
  bool operator==(const DepthBand&) const = default;
};
POSEIDON_STRUCT(DepthBand, "uuv.DepthBand", shallowest, deepest)

inline marine::Keys platform() { return marine::platform() + depth(); }

}  // namespace uuv
