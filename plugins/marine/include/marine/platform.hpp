#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

#include "poseidon/io.hpp"

namespace marine {

inline double wrapped(double radians) {
  constexpr double kTurn = 2 * std::numbers::pi;
  const double rest = radians - (kTurn * std::floor(radians / kTurn));
  return rest < 0 || rest >= kTurn ? 0 : rest;
}
inline double shortest_turn(double now, double wanted) {
  return std::remainder(wanted - now, 2 * std::numbers::pi);
}
inline bool is_yaw(double radians) { return std::abs(radians) <= 2 * std::numbers::pi; }

struct LocalPosition2D {
  double north = 0;
  double east = 0;
  bool operator==(const LocalPosition2D&) const = default;
};
POSEIDON_STRUCT(LocalPosition2D, "marine.LocalPosition2D", north, east)

struct GeoPosition2D {
  double latitude = std::numeric_limits<double>::quiet_NaN();
  double longitude = std::numeric_limits<double>::quiet_NaN();
  bool operator==(const GeoPosition2D&) const = default;
};
POSEIDON_STRUCT(GeoPosition2D, "marine.GeoPosition2D", latitude, longitude)
POSEIDON_DECIMALS(GeoPosition2D, latitude, 6)
POSEIDON_DECIMALS(GeoPosition2D, longitude, 6)

struct Velocity2D {
  double north = 0;
  double east = 0;
  bool operator==(const Velocity2D&) const = default;
};
POSEIDON_STRUCT(Velocity2D, "marine.Velocity2D", north, east)

inline bool is_origin(const GeoPosition2D& place) {
  return std::abs(place.latitude) < 90 && std::abs(place.longitude) <= 180;
}

inline LocalPosition2D metres_per_degree(const GeoPosition2D& origin) {
  constexpr double kEquator = 6378137;
  constexpr double kEccentricity2 = 0.00669437999014;
  constexpr double kDegrees = 180 / std::numbers::pi;
  const double latitude = origin.latitude / kDegrees;
  const double sine = std::sin(latitude);
  const double flat = 1 - (kEccentricity2 * sine * sine);
  const double across = kEquator / std::sqrt(flat);
  const double along = across * (1 - kEccentricity2) / flat;
  return {.north = along / kDegrees, .east = across * std::cos(latitude) / kDegrees};
}

inline GeoPosition2D to_geo(const GeoPosition2D& origin, const LocalPosition2D& local) {
  const LocalPosition2D degree = metres_per_degree(origin);
  return {.latitude = origin.latitude + (local.north / degree.north),
          .longitude = std::remainder(origin.longitude + (local.east / degree.east), 360)};
}
inline LocalPosition2D to_local(const GeoPosition2D& origin, const GeoPosition2D& place) {
  const LocalPosition2D degree = metres_per_degree(origin);
  return {.north = (place.latitude - origin.latitude) * degree.north,
          .east = std::remainder(place.longitude - origin.longitude, 360) * degree.east};
}

struct LocalCircle {
  LocalPosition2D center{.north = std::numeric_limits<double>::quiet_NaN(),
                         .east = std::numeric_limits<double>::quiet_NaN()};
  double radius = std::numeric_limits<double>::quiet_NaN();
  bool operator==(const LocalCircle&) const = default;
};
POSEIDON_STRUCT(LocalCircle, "marine.LocalCircle", center, radius)

struct GeoCircle {
  GeoPosition2D center;
  double radius = std::numeric_limits<double>::quiet_NaN();
  bool operator==(const GeoCircle&) const = default;
};
POSEIDON_STRUCT(GeoCircle, "marine.GeoCircle", center, radius)

struct Contact {
  std::int32_t id = 0;
  GeoPosition2D position;
  std::optional<double> course = std::nullopt;
  std::optional<double> speed = std::nullopt;
  bool operator==(const Contact&) const = default;
};
POSEIDON_STRUCT(Contact, "marine.Contact", id, position, course, speed)
POSEIDON_DECIMALS(Contact, course, 3)
POSEIDON_DECIMALS(Contact, speed, 2)

struct Level {
  std::optional<double> depth = std::nullopt;
  std::optional<double> altitude = std::nullopt;
  bool operator==(const Level&) const = default;
};
POSEIDON_STRUCT(Level, "marine.Level", depth, altitude)

enum class VehicleType : std::uint8_t { Unknown, Surface, Underwater };
POSEIDON_ENUM(VehicleType, "marine.VehicleType", Unknown, Surface, Underwater)

struct PlatformSpec {
  VehicleType type = VehicleType::Unknown;
  double min_speed = std::numeric_limits<double>::quiet_NaN();
  double max_speed = std::numeric_limits<double>::quiet_NaN();
  double yaw_rate = std::numeric_limits<double>::quiet_NaN();
  std::optional<double> max_depth = std::nullopt;
  bool operator==(const PlatformSpec&) const = default;
};
POSEIDON_STRUCT(PlatformSpec, "marine.PlatformSpec", type, min_speed, max_speed, yaw_rate,
                max_depth)

inline constexpr double kMaxAge = 1;
inline constexpr double kSharedMaxAge = 60;

struct Keys {
  std::vector<poseidon::Key> telemetry;
  std::vector<poseidon::Key> commands;
};
inline Keys operator+(Keys sum, const Keys& more) {
  sum.telemetry.insert(sum.telemetry.end(), more.telemetry.begin(), more.telemetry.end());
  sum.commands.insert(sum.commands.end(), more.commands.begin(), more.commands.end());
  return sum;
}

inline Keys spec() {
  return {.telemetry = {poseidon::telemetry("platform.spec", poseidon::type_of<PlatformSpec>(),
                                            "What the vehicle is and what it can do")},
          .commands = {}};
}

inline Keys nav() {
  return {.telemetry = {poseidon::telemetry("nav.position", poseidon::type_of<LocalPosition2D>(),
                                            "Where the vehicle is, metres north and east", kMaxAge),
                        poseidon::shared(poseidon::telemetry(
                                             "nav.geo_position", poseidon::type_of<GeoPosition2D>(),
                                             "The same place on the Earth, degrees", kMaxAge),
                                         kSharedMaxAge),
                        poseidon::telemetry("nav.yaw", poseidon::Type::Float,
                                            "Where it points, radians from true north", kMaxAge),
                        poseidon::telemetry("nav.speed", poseidon::Type::Float,
                                            "Speed over ground, m/s", kMaxAge),
                        poseidon::telemetry("nav.current", poseidon::type_of<Velocity2D>(),
                                            "How the water moves, m/s north and east", kMaxAge)},
          .commands = {}};
}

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

inline Keys detector() {
  return {.telemetry = {poseidon::shared(
              poseidon::telemetry("detector.contact", poseidon::type_of<Contact>(),
                                  "The nearest vessel in sight", kMaxAge),
              kSharedMaxAge)},
          .commands = {}};
}

inline Keys platform() {
  return spec() + nav() + autopilot() + engineering() + payload() + comms();
}

}  // namespace marine
