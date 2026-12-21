#pragma once

#include <optional>
#include <vector>

#include "poseidon/io.hpp"

// The UUV domain: the types and world keys that underwater-vehicle Ios and behaviors agree on. An
// Io declares the services it provides, a behavior binds to the key names, and so a behavior runs
// on any platform whose Ios cover the keys it uses. Poseidon Core and Forge know none of this.
// Telemetry flows up, setpoints flow down, and the platform keeps the last word: when
// `autopilot.engaged` is false it is not following the setpoints.
// Frames and units: metres in a local frame, headings in degrees true in [0, 360), speeds in m/s.
namespace uuv {

// A place in the local frame, in metres. Depth is positive down, and 0 is the surface. A mission
// file and the API call it `uuv.Point`. A type is named for the domain, a key for its service.
struct Point {
  double north = 0;
  double east = 0;
  double depth = 0;
  bool operator==(const Point&) const = default;
};
POSEIDON_STRUCT(Point, "uuv.Point", north, east, depth)

// How long a key of the domain stays in force, in seconds. A setpoint the tree stops writing
// holds that long, then becomes its failsafe.
inline constexpr double kMaxAge = 1;

// The keys of one service, or of several: what an IoManifest takes. An Io for two services
// declares their sum: `uuv::nav() + uuv::engineering()`.
struct Keys {
  std::vector<poseidon::Key> telemetry;
  std::vector<poseidon::Key> commands;
};
inline Keys operator+(Keys sum, const Keys& more) {
  sum.telemetry.insert(sum.telemetry.end(), more.telemetry.begin(), more.telemetry.end());
  sum.commands.insert(sum.commands.end(), more.commands.begin(), more.commands.end());
  return sum;
}

inline Keys nav() {
  return {.telemetry = {poseidon::telemetry("nav.position", poseidon::type_of<Point>(),
                                            "Where the vehicle is, metres north, east and down",
                                            kMaxAge),
                        poseidon::telemetry("nav.heading", poseidon::Type::Float, "Degrees true",
                                            kMaxAge),
                        poseidon::telemetry("nav.speed", poseidon::Type::Float,
                                            "Speed over ground, m/s", kMaxAge)},
          .commands = {}};
}

// The failsafes are stop and surface. Heading has none, so the platform holds the heading it has.
inline Keys autopilot() {
  return {
      .telemetry = {poseidon::telemetry(
          "autopilot.engaged", poseidon::Type::Bool,
          "The platform is following the setpoints. False: it took control or stopped", kMaxAge)},
      .commands = {poseidon::command("autopilot.heading", poseidon::Type::Float, "Degrees true",
                                     kMaxAge, std::nullopt),
                   poseidon::command("autopilot.speed", poseidon::Type::Float,
                                     "Speed through the water, m/s", kMaxAge, 0.0),
                   poseidon::command("autopilot.depth", poseidon::Type::Float,
                                     "Metres, 0 is the surface", kMaxAge, 0.0)}};
}

inline Keys engineering() {
  return {.telemetry = {poseidon::telemetry("engineering.battery", poseidon::Type::Float,
                                            "Charge left, 0 to 1", kMaxAge)},
          .commands = {}};
}

// The failsafe is payload off.
inline Keys payload() {
  return {.telemetry = {poseidon::telemetry("payload.active", poseidon::Type::Bool,
                                            "The payload is on", kMaxAge)},
          .commands = {poseidon::command("payload.enable", poseidon::Type::Bool,
                                         "Turn the payload on", kMaxAge, false)}};
}

inline Keys comms() {
  return {.telemetry = {poseidon::telemetry("comms.connected", poseidon::Type::Bool,
                                            "A link to an operator is up", kMaxAge)},
          .commands = {}};
}

// Every service at once, for an Io that is the whole platform.
inline Keys platform() { return nav() + autopilot() + engineering() + payload() + comms(); }

}  // namespace uuv
