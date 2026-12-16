#pragma once

#include <vector>

#include "poseidon/io.hpp"

// The platform profile: the world keys every vehicle's platform I/O declares, whatever is behind
// it (the simulator, HoloOcean, a real autopilot). Behaviors bind to these names and so run on any
// of them. Telemetry flows up from the platform's services, setpoints flow down, and the platform
// keeps the last word: when `autopilot.engaged` is false it is not following the setpoints.
namespace poseidon {

namespace nav {
// A place in the local frame, in metres. Depth is positive down, and 0 is the surface.
struct Point {
  double north = 0;
  double east = 0;
  double depth = 0;
  bool operator==(const Point&) const = default;
};
POSEIDON_STRUCT(Point, "nav.Point", north, east, depth)
}  // namespace nav

// How long a profile key stays in force, in seconds.
inline constexpr double kPlatformMaxAge = 1;

// Frames and units: a position is a nav.Point, in metres in a local frame, headings are
// degrees true in [0, 360), speeds are m/s.
inline std::vector<Key> platform_telemetry() {
  const double max_age_s = kPlatformMaxAge;
  return {
      telemetry("nav.position", type_of<nav::Point>(),
                "Where the vehicle is, metres north, east and down", max_age_s),
      telemetry("nav.heading", Type::Float, "Degrees true", max_age_s),
      telemetry("nav.speed", Type::Float, "Speed over ground, m/s", max_age_s),
      telemetry("autopilot.engaged", Type::Bool,
                "The platform is following the setpoints. False: it took control or stopped",
                max_age_s),
      telemetry("engineering.battery", Type::Float, "Charge left, 0 to 1", max_age_s),
      telemetry("payload.active", Type::Bool, "The payload is on", max_age_s),
      telemetry("comms.connected", Type::Bool, "A link to an operator is up", max_age_s),
  };
}

// A setpoint the tree stops writing holds for `max_age_s`, then becomes its failsafe: stop,
// surface, payload off. Heading has none, so the platform holds the heading it has.
inline std::vector<Key> platform_commands() {
  const double max_age_s = kPlatformMaxAge;
  return {
      command("autopilot.heading", Type::Float, "Degrees true", max_age_s, std::nullopt),
      command("autopilot.speed", Type::Float, "Speed through the water, m/s", max_age_s, 0.0),
      command("autopilot.depth", Type::Float, "Metres, 0 is the surface", max_age_s, 0.0),
      command("payload.enable", Type::Bool, "Turn the payload on", max_age_s, false),
  };
}

}  // namespace poseidon
