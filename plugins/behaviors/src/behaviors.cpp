#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

namespace {
using marine::GeoPosition2D;
using marine::Level;
using marine::LocalPosition2D;
using marine::PlatformSpec;
using marine::Velocity2D;
using poseidon::In;
using poseidon::Out;
using poseidon::Ref;
using poseidon::State;
using poseidon::Status;
using poseidon::TickContext;
using poseidon::Value;

std::string_view above_zero(const Value& value) {
  const double number = std::get<double>(value);
  return std::isfinite(number) && number > 0 ? "" : "a number above zero";
}
std::string_view point(const Value& value) {
  const auto given = from_value<LocalPosition2D>(value);
  if (!std::isfinite(given.north)) {
    return "a point whose 'north' is a real number";
  }
  return std::isfinite(given.east) ? "" : "a point whose 'east' is a real number";
}
std::string_view on_earth(const Value& value) {
  const auto given = from_value<GeoPosition2D>(value);
  if (!(std::abs(given.latitude) <= 90)) {
    return "a place whose 'latitude' is from -90 to 90";
  }
  return std::abs(given.longitude) <= 180 ? "" : "a place whose 'longitude' is from -180 to 180";
}
std::string_view capable(const Value& value) {
  const auto spec = from_value<PlatformSpec>(value);
  if (spec.type == marine::VehicleType::Unknown) {
    return "a vehicle whose 'type' is Surface or Underwater";
  }
  const bool drives = std::isfinite(spec.max_speed) && spec.max_speed > 0 && spec.min_speed >= 0 &&
                      spec.min_speed <= spec.max_speed;
  if (!drives) {
    return "a vehicle whose 'max_speed' is a number above zero and whose 'min_speed' is from 0 to "
           "that";
  }
  const bool turns = spec.yaw_rate > 0 && spec.yaw_rate <= std::numbers::pi;
  if (!turns) {
    return "a vehicle whose 'yaw_rate' is in radians/s, above zero and at most pi";
  }
#ifndef POSEIDON_SURFACE
  if (!spec.max_depth) {
    return "a vehicle that dives: its 'max_depth' is left out";
  }
#endif
  return spec.max_depth.value_or(0) >= 0 ? "" : "a vehicle whose 'max_depth' is 0 or more";
}
std::string_view flow(const Value& value) {
  const auto given = from_value<std::optional<Velocity2D>>(value).value_or(Velocity2D{});
  if (!std::isfinite(given.north)) {
    return "a current whose 'north' is a real number";
  }
  return std::isfinite(given.east) ? "" : "a current whose 'east' is a real number";
}
std::string_view direction(const Value& value) {
  return marine::is_yaw(std::get<double>(value)) ? "" : "in radians, from -2 pi to 2 pi";
}
std::string_view fraction(const Value& value) {
  const double number = std::get<double>(value);
  return number >= 0 && number <= 1 ? "" : "from 0 to 1";
}

struct Leg {
  double range;
  double bearing;
  double climb;
};

struct Arrival {
  double speed;
  double radius;
};

#ifdef POSEIDON_SURFACE
std::string_view left_out(const Value& /*value*/) {
  return "left out: a surface vehicle has no depth";
}
class Depth {
 public:
  explicit Depth(poseidon::Node* node)
      : level_{node, "level", "Leave it out: a surface vehicle has no depth", left_out} {}
  [[nodiscard]] double climb(TickContext& ctx, const PlatformSpec& /*spec*/) const {
    static_cast<void>(level_(ctx));
    return 0;
  }
  void hold(TickContext& /*ctx*/) const {}

 private:
  In<std::optional<Level>> level_;
};
#else
constexpr double kRounding = 1e-6;

std::string_view one_of_the_two(const Value& value) {
  const auto level = from_value<Level>(value);
  if (level.depth && level.altitude) {
    return "a 'depth' or an 'altitude', not both: take one away with ~, as in { altitude: 5, "
           "depth: ~ }";
  }
  if (!level.depth && !level.altitude) {
    return "a 'depth' or an 'altitude'";
  }
  if (level.depth) {
    return std::isfinite(*level.depth) && *level.depth >= 0 ? "" : "a 'depth' of 0 or more";
  }
  return std::isfinite(*level.altitude) && *level.altitude > 0 ? "" : "an 'altitude' above 0";
}
std::string_view real(const Value& value) {
  return std::isfinite(std::get<double>(value)) ? "" : "a real number";
}
class Depth {
 public:
  explicit Depth(poseidon::Node* node)
      : level_{node, "level", "The depth, or the altitude above the seabed, to be at, metres",
               one_of_the_two},
        vehicle_depth_{node, "vehicle_depth", "How deep the vehicle is, metres", Ref{"nav.depth"},
                       real},
        vehicle_altitude_{node, "vehicle_altitude",
                          "How high above the seabed the vehicle is, metres. Only for an altitude",
                          Ref{"nav.altitude"}, real},
        depth_setpoint_{node, "depth_setpoint", "Metres", Ref{"autopilot.depth"}},
        told_shallow_{node} {}
  [[nodiscard]] double climb(TickContext& ctx, const PlatformSpec& spec) {
    const double deepest = spec.max_depth.value_or(0);
    const double wanted = setpoint(ctx);
    if (wanted > deepest + kRounding) {
      const std::optional<double> altitude = level_(ctx).altitude;
      throw std::runtime_error(
          altitude
              ? std::format(
                    "an altitude of {} m is too low here: the seabed is {:.1f} m deep, and this "
                    "vehicle goes to {} m at most",
                    *altitude, wanted + *altitude, deepest)
              : std::format("a depth of {} m is too deep: this vehicle goes to {} m at most",
                            wanted, deepest));
    }
    if (wanted < -kRounding && !*told_shallow_) {
      ctx.fault(std::format(
          "the water is shallower than an altitude of {} m: the vehicle drives at the surface",
          level_(ctx).altitude.value_or(0)));
      *told_shallow_ = true;
    }
    return std::abs(std::max(0.0, wanted) - vehicle_depth_(ctx));
  }
  void hold(TickContext& ctx) const { depth_setpoint_.set(ctx, std::max(0.0, setpoint(ctx))); }

 private:
  [[nodiscard]] double setpoint(const TickContext& ctx) const {
    const Level& level = level_(ctx);
    if (level.depth) {
      return *level.depth;
    }
    const std::optional<double> above_seabed = vehicle_altitude_(ctx);
    if (!above_seabed) {
      throw std::runtime_error(
          "an altitude needs 'nav.altitude', which has no value: the seabed is out of the sensor's "
          "range, or this platform does not measure it");
    }
    return vehicle_depth_(ctx) + *above_seabed - level.altitude.value_or(0);
  }

  In<Level> level_;
  In<double> vehicle_depth_;
  In<std::optional<double>> vehicle_altitude_;
  Out<double> depth_setpoint_;
  State<bool> told_shallow_;
};
#endif

class LocalPlace {
 public:
  LocalPlace(poseidon::Node* node, const std::string& name, const std::string& meaning)
      : place_{node, name, meaning + ", metres north and east", point},
        position_{node, "position", "Where the vehicle is, metres north and east",
                  Ref{"nav.position"}, point} {}

  [[nodiscard]] LocalPosition2D way(const TickContext& ctx) const {
    const LocalPosition2D there = place_(ctx);
    const LocalPosition2D here = position_(ctx);
    return {.north = there.north - here.north, .east = there.east - here.east};
  }

 private:
  In<LocalPosition2D> place_;
  In<LocalPosition2D> position_;
};

class GlobalPlace {
 public:
  GlobalPlace(poseidon::Node* node, const std::string& name, const std::string& meaning)
      : place_{node, name, meaning + ", latitude and longitude in degrees", on_earth},
        position_{node, "position", "Where the vehicle is, latitude and longitude in degrees",
                  Ref{"nav.geo_position"}, on_earth} {}

  [[nodiscard]] LocalPosition2D way(const TickContext& ctx) const {
    return marine::to_local(position_(ctx), place_(ctx));
  }

 private:
  In<GeoPosition2D> place_;
  In<GeoPosition2D> position_;
};

constexpr double kFacing = 0.1;

class Pilot {
 public:
  explicit Pilot(poseidon::Node* node)
      : depth_{node},
        yaw_{node, "vehicle_yaw", "Where the vehicle points, radians from true north",
             Ref{"nav.yaw"}, direction},
        spec_{node, "spec", "What the vehicle can do", Ref{"platform.spec"}, capable},
        current_{node, "current", "How the water moves, m/s. Not known: taken as still",
                 Ref{"nav.current"}, flow},
        yaw_setpoint_{node, "yaw_setpoint", "Radians from true north", Ref{"autopilot.yaw"}},
        speed_setpoint_{node, "speed_setpoint", "m/s", Ref{"autopilot.speed"}},
        warned_{node},
        told_too_fast_{node} {}

  [[nodiscard]] Leg leg(TickContext& ctx, const LocalPosition2D& way) {
    return {.range = std::hypot(way.north, way.east),
            .bearing = std::atan2(way.east, way.north),
            .climb = depth_.climb(ctx, spec_(ctx))};
  }
  [[nodiscard]] Velocity2D current(const TickContext& ctx) const {
    return current_(ctx).value_or(Velocity2D{});
  }
  [[nodiscard]] bool steers_at_rest(const TickContext& ctx) const {
    return spec_(ctx).min_speed == 0;
  }
  [[nodiscard]] double reachable(const TickContext& ctx, double speed) const {
    const PlatformSpec& spec = spec_(ctx);
    return std::clamp(speed, spec.min_speed, spec.max_speed);
  }
  [[nodiscard]] double capped(TickContext& ctx, double speed) {
    const double top = spec_(ctx).max_speed;
    if (speed <= top) {
      return speed;
    }
    if (!*told_too_fast_) {
      ctx.fault(std::format("a speed of {} m/s is too fast: this vehicle goes {} m/s at most",
                            speed, top));
    }
    *told_too_fast_ = true;
    return top;
  }
  [[nodiscard]] double turning_circle(const TickContext& ctx, double speed) const {
    return reachable(ctx, speed) / spec_(ctx).yaw_rate;
  }

  [[nodiscard]] double headway(const TickContext& ctx, const Leg& leg, double speed) const {
    speed = reachable(ctx, speed);
    const Set set = set_on(ctx, leg.bearing);
    return std::abs(set.across) < speed
               ? set.along + std::sqrt((speed * speed) - (set.across * set.across))
               : 0;
  }

  struct Circle {
    double radius;
    double speed;
  };
  struct Circling {
    double speed;
    bool fits;
  };
  [[nodiscard]] Circling circling(const TickContext& ctx, const Circle& circle) const {
    const Velocity2D water = current(ctx);
    const double flow = std::hypot(water.north, water.east);
    const double turn = spec_(ctx).yaw_rate * circle.radius;
    const double half = (turn / 2) - flow;
    const double root = (half * half) - (flow * flow);
    const bool any = half >= flow;
    const double speed =
        reachable(ctx, std::min(circle.speed, any ? half + std::sqrt(root) : turn));
    const double needed = (speed + flow) * (speed + flow) / speed;
    return {.speed = speed, .fits = needed <= turn * (1 + 1e-9)};
  }
  [[nodiscard]] bool overpowered(const TickContext& ctx, double speed) const {
    const Velocity2D water = current(ctx);
    return std::hypot(water.north, water.east) >= reachable(ctx, speed);
  }
  void warn(TickContext& ctx, std::string_view what) {
    if (!*warned_) {
      ctx.fault(what);
    }
    *warned_ = true;
  }

  void stop(TickContext& ctx, double yaw) const { command(ctx, {.yaw = yaw, .speed = 0}); }

  void refuse_a_yaw_it_cannot_turn_to(const TickContext& ctx) const {
    if (!steers_at_rest(ctx)) {
      throw std::runtime_error(std::format(
          "a yaw at the target needs a vehicle that turns on the spot: this one steers from {} m/s "
          "up",
          spec_(ctx).min_speed));
    }
  }
  [[nodiscard]] bool faces(const TickContext& ctx, double yaw) const {
    return std::abs(marine::shortest_turn(yaw_(ctx), yaw)) <= kFacing;
  }

  void follow(TickContext& ctx, double course, double speed) const {
    speed = reachable(ctx, speed);
    const double yaw = crabbed(ctx, course, speed);
    const double gain = std::max(0.0, std::cos(yaw - yaw_(ctx)));
    command(ctx, {.yaw = yaw, .speed = reachable(ctx, speed * gain)});
  }

  void drive(TickContext& ctx, const Leg& leg, const Arrival& arrival) const {
    double speed = reachable(ctx, arrival.speed);
    double yaw = speed > 0 ? crabbed(ctx, leg.bearing, speed) : leg.bearing;
    const double now = yaw_(ctx);
    const double off = std::abs(marine::shortest_turn(now, yaw));
    const double across = off < std::numbers::pi / 2 ? std::sin(off) : 1;
    const double needed = 2 * across * turning_circle(ctx, speed);
    if (needed > leg.range) {
      speed *= leg.range / needed;
    }
    if (const double slowest = spec_(ctx).min_speed; speed < slowest) {
      speed = slowest;
      const double circle = turning_circle(ctx, speed);
      const double ahead = leg.range * std::cos(off);
      const double middle = std::hypot(ahead, circle - (leg.range * std::sin(off)));
      const double miss = ahead > 0 ? 0.75 * arrival.radius : 0;
      yaw = middle < circle - miss ? now : yaw;
    }
    command(ctx, {.yaw = yaw, .speed = speed});
  }

 private:
  struct Set {
    double along;
    double across;
  };
  [[nodiscard]] Set set_on(const TickContext& ctx, double course) const {
    const Velocity2D water = current(ctx);
    return {.along = (water.north * std::cos(course)) + (water.east * std::sin(course)),
            .across = (water.east * std::cos(course)) - (water.north * std::sin(course))};
  }
  [[nodiscard]] double crabbed(const TickContext& ctx, double course, double speed) const {
    const double sine = std::clamp(set_on(ctx, course).across / speed, -1.0, 1.0);
    return course - std::asin(sine);
  }
  struct Setpoints {
    double yaw;
    double speed;
  };
  void command(TickContext& ctx, const Setpoints& wanted) const {
    yaw_setpoint_.set(ctx, marine::wrapped(wanted.yaw));
    speed_setpoint_.set(ctx, wanted.speed);
    depth_.hold(ctx);
  }

  Depth depth_;
  In<double> yaw_;
  In<PlatformSpec> spec_;
  In<std::optional<Velocity2D>> current_;
  Out<double> yaw_setpoint_;
  Out<double> speed_setpoint_;
  State<bool> warned_;
  State<bool> told_too_fast_;
};

constexpr double kAtDepth = 1;

template <class Place>
class MoveToWaypoint : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const std::optional<double> yaw = yaw_(ctx);
    if (yaw) {
      pilot_.refuse_a_yaw_it_cannot_turn_to(ctx);
    }
    const Leg leg = pilot_.leg(ctx, target_.way(ctx));
    const double radius = radius_(ctx);
    const bool faces = !yaw || pilot_.faces(ctx, *yaw);
    if (leg.range <= radius && leg.climb <= std::min(radius, kAtDepth) && faces) {
      return Status::Success;
    }
    const double speed = pilot_.capped(ctx, speed_(ctx));
    if (yaw && turns_here(ctx, {.range = leg.range, .radius = radius}, faces)) {
      pilot_.stop(ctx, *yaw);
      return Status::Running;
    }
    const double close = yaw ? radius / 2 : radius;
    if (leg.range > close && pilot_.headway(ctx, leg, speed) <= 0) {
      pilot_.warn(ctx, "the current is too strong to reach the target at this speed");
    }
    pilot_.drive(ctx, leg, {.speed = leg.range > close ? speed : 0, .radius = close});
    return Status::Running;
  }

 private:
  struct Nearness {
    double range;
    double radius;
  };
  bool turns_here(TickContext& ctx, const Nearness& near, bool faces) {
    if (*turning_ && near.range > near.radius && !faces) {
      pilot_.warn(ctx,
                  "the vehicle leaves the target before it has turned to its yaw, and drives back: "
                  "a wider radius gives it more time");
    }
    *turning_ = near.range <= (*turning_ ? near.radius : near.radius / 2);
    return *turning_;
  }

  Place target_{this, "target", "Where to go"};
  In<std::optional<double>> yaw_{
      this, "yaw", "Where to point on arrival, radians from true north. Left out: anywhere",
      direction};
  In<double> radius_{this, "radius", "How close counts as there, metres. In depth, 1 at most", 2.0,
                     above_zero};
  In<double> speed_{this, "speed", "m/s, kept between the vehicle's slowest and its top speed", 1.0,
                    above_zero};
  State<bool> turning_{this};
  Pilot pilot_{this};
};

template <class Place>
class Drift : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const LocalPosition2D center = center_.way(ctx);
    const double radius = radius_(ctx);
    const Velocity2D water = pilot_.current(ctx);
    const double strength = std::hypot(water.north, water.east);
    const double ahead = strength > 0 ? radius / 2 / strength : 0;
    const Leg leg = pilot_.leg(ctx, {.north = center.north - (water.north * ahead),
                                     .east = center.east - (water.east * ahead)});
    const double close = radius / 2;
    const bool dive = !pilot_.steers_at_rest(ctx) && leg.climb > kAtDepth;
    *returning_ =
        dive || (*returning_ ? leg.range > close : pilot_.leg(ctx, center).range > radius);
    const double speed = pilot_.capped(ctx, speed_(ctx));
    if (pilot_.overpowered(ctx, speed)) {
      pilot_.warn(ctx, "the current is too strong to come back to the area at this speed");
    }
    if (*returning_) {
      pilot_.drive(ctx, leg, {.speed = speed, .radius = close});
    } else {
      pilot_.stop(ctx, leg.bearing);
    }
    return Status::Running;
  }

 private:
  Place center_{this, "center", "The middle of the area"};
  In<double> radius_{this, "radius", "The area's radius, metres", above_zero};
  In<double> speed_{this, "speed",
                    "For the drive back, m/s, kept between the vehicle's slowest and its top speed",
                    1.0, above_zero};
  Pilot pilot_{this};
  State<bool> returning_{this};
};

template <class Place>
class Loiter : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const double radius = radius_(ctx);
    const double tightest = pilot_.turning_circle(ctx, 0);
    if (tightest > radius) {
      throw std::runtime_error(
          std::format("a radius of {} m is too tight: this vehicle needs at least {:.1f} m to turn",
                      radius, (std::floor(tightest * 10) + 1) / 10));
    }
    const double asked = pilot_.capped(ctx, speed_(ctx));
    const auto [speed, fits] = pilot_.circling(ctx, {.radius = radius, .speed = asked});
    if (pilot_.overpowered(ctx, asked)) {
      pilot_.warn(ctx, "the current is too strong to hold the circle at this speed");
    } else if (!fits) {
      pilot_.warn(
          ctx,
          "the vehicle cannot turn tight enough for this circle in this current: make it wider");
    }
    const Leg leg = pilot_.leg(ctx, center_.way(ctx));
    const double lean = (2 - std::clamp(leg.range / radius, 0.0, 2.0)) * std::numbers::pi / 2;
    pilot_.follow(ctx, leg.bearing + (clockwise_(ctx) ? -lean : lean), speed);
    return Status::Running;
  }

 private:
  Place center_{this, "center", "The middle of the area"};
  In<double> radius_{this, "radius", "The circle's radius, metres", 10.0, above_zero};
  In<double> speed_{this, "speed",
                    "m/s, kept between the vehicle's slowest and its top speed. Slower if it "
                    "cannot turn that tight",
                    0.5, above_zero};
  In<bool> clockwise_{this, "clockwise", "Which way round", true};
  Pilot pilot_{this};
};

class PlatformReady : public poseidon::Condition {
 public:
  bool evaluate(TickContext& ctx) override {
    return engaged_(ctx) && battery_(ctx) > reserve_(ctx);
  }

 private:
  In<double> reserve_{this, "reserve", "Charge to keep, 0 to 1", 0.0, fraction};
  In<bool> engaged_{this, "engaged", "", Ref{"autopilot.engaged"}};
  In<double> battery_{this, "battery", "Charge left, 0 to 1", Ref{"engineering.battery"}};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<MoveToWaypoint<LocalPlace>>(
      "LocalMoveToWaypoint", "Drives to a point in metres and succeeds within radius of it.");
  registry.add<MoveToWaypoint<GlobalPlace>>(
      "GlobalMoveToWaypoint",
      "Drives to a latitude and longitude and succeeds within radius of it.");
  registry.add<Drift<LocalPlace>>(
      "LocalDrift", "Drifts inside an area and drives back in when carried out of it. In metres.");
  registry.add<Drift<GlobalPlace>>(
      "GlobalDrift",
      "Drifts inside an area and drives back in when carried out of it. In latitude and "
      "longitude.");
  registry.add<Loiter<LocalPlace>>(
      "LocalLoiter", "Circles a point in metres slowly to hold position at low power.");
  registry.add<Loiter<GlobalPlace>>(
      "GlobalLoiter", "Circles a latitude and longitude slowly to hold position at low power.");
  registry.add<PlatformReady>(
      "PlatformReady",
      "Fails once the platform takes control or the battery is down to a reserve.");
}
