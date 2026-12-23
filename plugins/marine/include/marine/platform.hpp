#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

#include "poseidon/io.hpp"

// The marine domain: the types and world keys that the Ios and behaviors of every vehicle at sea
// agree on, on the surface or under it. An Io declares the services it provides, a behavior binds
// to the key names, and so a behavior runs on any platform whose Ios cover the keys it uses. What
// only an underwater vehicle has is in uuv/platform.hpp. Poseidon Core and Forge know none of this.
// Telemetry flows up, setpoints flow down, and the platform keeps the last word: when
// `autopilot.engaged` is false it is not following the setpoints.
// Frames and units: metres in a local frame, speeds in m/s, and every angle of travel, a yaw or a
// course, in radians clockwise from true north, in [0, 2 pi). Only a latitude and a longitude are
// in degrees.
namespace marine {

// The same direction in [0, 2 pi), for one of any size.
inline double wrapped(double radians) {
  constexpr double kTurn = 2 * std::numbers::pi;
  const double rest = radians - (kTurn * std::floor(radians / kTurn));
  return rest < 0 || rest >= kTurn ? 0 : rest;  // near a whole turn it rounds to either side
}
// The short way from one yaw to another, radians, clockwise above zero: from -pi to pi.
inline double shortest_turn(double now, double wanted) {
  return std::remainder(wanted - now, 2 * std::numbers::pi);
}
// Whether it can be a yaw in radians: at most one turn either way. Most numbers in degrees are not.
inline bool is_yaw(double radians) { return std::abs(radians) <= 2 * std::numbers::pi; }

// A place in the platform's local frame, in metres from its origin. A mission file and the API call
// it `marine.LocalPosition2D`. A type is named for the domain, a key for its service.
struct LocalPosition2D {
  double north = 0;
  double east = 0;
  bool operator==(const LocalPosition2D&) const = default;
};
POSEIDON_STRUCT(LocalPosition2D, "marine.LocalPosition2D", north, east)

// A place on the Earth, in degrees, WGS 84. North and east are positive. What a mission is planned
// in, and what robots tell each other. A field left out is no number, which every check of a place
// refuses: as 0 it would be a real place, thousands of kilometres away.
struct GeoPosition2D {
  double latitude = std::numeric_limits<double>::quiet_NaN();
  double longitude = std::numeric_limits<double>::quiet_NaN();
  bool operator==(const GeoPosition2D&) const = default;
};
POSEIDON_STRUCT(GeoPosition2D, "marine.GeoPosition2D", latitude, longitude)

// A movement over the ground, in m/s.
struct Velocity2D {
  double north = 0;
  double east = 0;
  bool operator==(const Velocity2D&) const = default;
};
POSEIDON_STRUCT(Velocity2D, "marine.Velocity2D", north, east)

// Whether a local frame can have its origin there: a place on the Earth, off the poles, where no
// direction is east.
inline bool is_origin(const GeoPosition2D& place) {
  return std::abs(place.latitude) < 90 && std::abs(place.longitude) <= 180;
}

// How many metres north and east a degree of latitude and one of longitude are, beside `origin`.
inline LocalPosition2D metres_per_degree(const GeoPosition2D& origin) {
  constexpr double kEquator = 6378137;                 // the Earth's radius there, metres
  constexpr double kEccentricity2 = 0.00669437999014;  // of the ellipsoid, squared
  constexpr double kDegrees = 180 / std::numbers::pi;
  const double latitude = origin.latitude / kDegrees;
  const double sine = std::sin(latitude);
  const double flat = 1 - (kEccentricity2 * sine * sine);
  const double across = kEquator / std::sqrt(flat);           // radius of curvature, east
  const double along = across * (1 - kEccentricity2) / flat;  // and north
  return {.north = along / kDegrees, .east = across * std::cos(latitude) / kDegrees};
}

// Where a local position is on the Earth. `origin` is the local frame's zero, an is_origin place.
// For the platform's Io, which is what knows it. The frame is flat: 10 km from an origin at 45
// degrees the answer is about 9 m off, and the error grows with the square of the distance. Not for
// an origin beside a pole, where it can pass the pole.
inline GeoPosition2D to_geo(const GeoPosition2D& origin, const LocalPosition2D& local) {
  const LocalPosition2D degree = metres_per_degree(origin);
  return {.latitude = origin.latitude + (local.north / degree.north),
          .longitude = std::remainder(origin.longitude + (local.east / degree.east), 360)};
}
// The way back, in the same flat frame: metres north and east from `origin` to `place`. A behavior
// is not told its frame's origin and needs none. It measures from where the vehicle is, and adds
// that to `nav.position`:
//   const LocalPosition2D way = to_local(geo_position(ctx), contact.position);
inline LocalPosition2D to_local(const GeoPosition2D& origin, const GeoPosition2D& place) {
  const LocalPosition2D degree = metres_per_degree(origin);
  return {.north = (place.latitude - origin.latitude) * degree.north,
          .east = std::remainder(place.longitude - origin.longitude, 360) * degree.east};
}

// Another vessel, as a detector reports it. Its position is a geo position, so that a vehicle with
// another local origin can use the report. It holds no time: its age is that of the key, as for any
// telemetry, and two robots' clocks need not agree.
struct Contact {
  // The reporter's own number for it, the same while it keeps sight of it. Two reporters may
  // number one vessel differently: whether two contacts are one is for the reader to say.
  std::int32_t id = 0;
  GeoPosition2D position;
  // The way it moves, radians, and how fast, m/s over ground. Nothing: the reporter cannot tell
  // yet, as of a vessel it has seen once. That is not a vessel that lies still, whose speed is 0.
  std::optional<double> course = std::nullopt;
  std::optional<double> speed = std::nullopt;
  bool operator==(const Contact&) const = default;
};
POSEIDON_STRUCT(Contact, "marine.Contact", id, position, course, speed)

// Unknown is what an Io that forgets it reports, and the behaviors refuse it.
enum class VehicleType : std::uint8_t { Unknown, Surface, Underwater };
POSEIDON_ENUM(VehicleType, "marine.VehicleType", Unknown, Surface, Underwater)

// What a vehicle is and what it can do, as its own platform says it. A behavior plans within it, so
// one behavior and one mission fit every vehicle. A number left out is no number, which the
// behaviors refuse: only the platform knows it.
struct PlatformSpec {
  VehicleType type = VehicleType::Unknown;
  // Through the water, m/s. Slower than `min_speed` it does not steer. 0: it turns on the spot.
  double min_speed = std::numeric_limits<double>::quiet_NaN();
  double max_speed = std::numeric_limits<double>::quiet_NaN();
  // How fast it always turns at `min_speed`, radians/s, rounded down. With `min_speed` it is the
  // tightest circle that the vehicle can fly.
  double yaw_rate = std::numeric_limits<double>::quiet_NaN();
  std::optional<double> max_depth = std::nullopt;  // metres. Nothing: it cannot dive
  bool operator==(const PlatformSpec&) const = default;
};
POSEIDON_STRUCT(PlatformSpec, "marine.PlatformSpec", type, min_speed, max_speed, yaw_rate,
                max_depth)

// How long a key of the domain stays in force, in seconds. A setpoint that a flying tree stops
// writing holds that long, then nobody commands it. The Io then does what is safe, and what that
// has to be stands with each service's commands below. Behaviors rely on it.
inline constexpr double kMaxAge = 1;

// The keys of one service, or of several: what an IoManifest takes. An Io for two services
// declares their sum: `marine::nav() + marine::engineering()`.
struct Keys {
  std::vector<poseidon::Key> telemetry;
  std::vector<poseidon::Key> commands;
};
inline Keys operator+(Keys sum, const Keys& more) {
  sum.telemetry.insert(sum.telemetry.end(), more.telemetry.begin(), more.telemetry.end());
  sum.commands.insert(sum.commands.end(), more.commands.begin(), more.commands.end());
  return sum;
}

// The vehicle's own specification. It does not age: an Io may report it once.
inline Keys spec() {
  return {.telemetry = {poseidon::telemetry("platform.spec", poseidon::type_of<PlatformSpec>(),
                                            "What the vehicle is and what it can do")},
          .commands = {}};
}

// The platform's Io sets the origin of the local frame and reports both positions. A
// behavior reads the one that its mission's places are in. One that cannot tell the current leaves
// it out, and behaviors then take still water.
inline Keys nav() {
  return {.telemetry = {poseidon::telemetry("nav.position", poseidon::type_of<LocalPosition2D>(),
                                            "Where the vehicle is, metres north and east", kMaxAge),
                        poseidon::telemetry("nav.geo_position", poseidon::type_of<GeoPosition2D>(),
                                            "The same place on the Earth, degrees", kMaxAge),
                        poseidon::telemetry("nav.yaw", poseidon::Type::Float,
                                            "Where it points, radians from true north", kMaxAge),
                        poseidon::telemetry("nav.speed", poseidon::Type::Float,
                                            "Speed over ground, m/s", kMaxAge),
                        poseidon::telemetry("nav.current", poseidon::type_of<Velocity2D>(),
                                            "How the water moves, m/s north and east", kMaxAge)},
          .commands = {}};
}

// While nobody commands a speed, an Io stops the vehicle. What it does without a yaw is its
// choice.
inline Keys autopilot() {
  return {
      .telemetry = {poseidon::telemetry(
          "autopilot.engaged", poseidon::Type::Bool,
          "The platform is following the setpoints. False: it took control or stopped", kMaxAge)},
      .commands = {poseidon::command("autopilot.yaw", poseidon::Type::Float,
                                     "Where to point, radians from true north", kMaxAge),
                   poseidon::command("autopilot.speed", poseidon::Type::Float,
                                     "Speed through the water, m/s", kMaxAge)}};
}

inline Keys engineering() {
  return {.telemetry = {poseidon::telemetry("engineering.battery", poseidon::Type::Float,
                                            "Charge left, 0 to 1", kMaxAge)},
          .commands = {}};
}

// While nobody commands the payload, an Io turns it off.
inline Keys payload() {
  return {.telemetry = {poseidon::telemetry("payload.active", poseidon::Type::Bool,
                                            "The payload is on", kMaxAge)},
          .commands = {poseidon::command("payload.enable", poseidon::Type::Bool,
                                         "Turn the payload on", kMaxAge)}};
}

inline Keys comms() {
  return {.telemetry = {poseidon::telemetry("comms.connected", poseidon::Type::Bool,
                                            "A link to an operator is up", kMaxAge)},
          .commands = {}};
}

// What sees other vessels. Not in platform(), as not every vehicle has one: an Io that does adds
// it, `platform() + detector()`. It reports a contact again and again while it sees it, so one out
// of sight ages out. With several in sight the key holds the nearest.
inline Keys detector() {
  return {.telemetry = {poseidon::telemetry("detector.contact", poseidon::type_of<Contact>(),
                                            "The nearest vessel in sight", kMaxAge)},
          .commands = {}};
}

// Every service that every vehicle has, for an Io that is the whole platform of a surface vehicle.
inline Keys platform() {
  return spec() + nav() + autopilot() + engineering() + payload() + comms();
}

}  // namespace marine
