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

// Three ways to move a vehicle, written against the marine domain's keys, so they run on the
// simulator, HoloOcean and hardware alike. None writes a setpoint when it stops: an Io
// stops the vehicle that nobody commands.
// Built twice: for an underwater vehicle, and with POSEIDON_SURFACE for one that has no depth.
// `Depth` is the whole difference.
namespace {
using marine::GeoPosition2D;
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

// The ports' checks. The Core asks them of every literal before a tree runs and of every key's
// value as a behavior reads it, so the behaviors below take their inputs as good.
std::string_view real(const Value& value) {
  return std::isfinite(std::get<double>(value)) ? "" : "a real number";
}
// A distance or a speed.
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
// Written so that a NaN is refused too.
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
  // Written so that no NaN passes.
  const bool drives = std::isfinite(spec.max_speed) && spec.max_speed > 0 && spec.min_speed >= 0 &&
                      spec.min_speed <= spec.max_speed;
  if (!drives) {
    return "a vehicle whose 'max_speed' is a number above zero and whose 'min_speed' is from 0 to "
           "that";
  }
  // Half a circle in a second is more than any vessel turns, and less than most rates in degrees.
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
// A share of the battery.
std::string_view fraction(const Value& value) {
  const double number = std::get<double>(value);
  return number >= 0 && number <= 1 ? "" : "from 0 to 1";
}

// The way from the vehicle to a point at a depth.
struct Leg {
  double range;    // over the ground, metres
  double bearing;  // degrees true
  double climb;    // depth still to change, metres, never negative
};

// How to end a leg.
struct Arrival {
  double speed;   // m/s. 0 is as slow as the vehicle can go
  double radius;  // how near counts as there, metres
};

#ifdef POSEIDON_SURFACE
std::string_view left_out(const Value& /*value*/) {
  return "left out: a surface vehicle has no depth";
}
// The port is there so that a subtree can pass on a depth it was not given, and one saved subtree
// serves both kinds of vehicle.
class Depth {
 public:
  explicit Depth(poseidon::Node* node)
      : depth_{node, "depth", "Leave it out: a surface vehicle has no depth", left_out} {}
  // Reads the port, so that a key bound to it is refused like a number is.
  [[nodiscard]] double climb(const TickContext& ctx, const PlatformSpec& /*spec*/) const {
    return depth_(ctx).value_or(0);
  }
  void hold(TickContext& /*ctx*/) const {}

 private:
  In<std::optional<double>> depth_;
};
#else
// A depth the vehicle can be sent to.
std::string_view below(const Value& value) {
  const double number = std::get<double>(value);
  return std::isfinite(number) && number >= 0 ? "" : "at or below the surface";
}
// The depth to be at, the vehicle's own, and the setpoint.
class Depth {
 public:
  explicit Depth(poseidon::Node* node)
      : depth_{node, "depth", "How deep to be, metres. 0 is the surface", below},
        vehicle_depth_{node, "vehicle_depth", "How deep the vehicle is, metres", Ref{"nav.depth"},
                       real},
        depth_setpoint_{node, "depth_setpoint", "Metres", Ref{"autopilot.depth"}} {}
  // Metres still to change, never negative. Fails the behavior on a depth out of the vehicle's
  // reach.
  [[nodiscard]] double climb(const TickContext& ctx, const PlatformSpec& spec) const {
    const double depth = depth_(ctx);
    const double deepest = spec.max_depth.value_or(0);
    if (depth > deepest) {
      throw std::runtime_error(std::format(
          "a depth of {} m is too deep: this vehicle goes to {} m at most", depth, deepest));
    }
    return std::abs(depth - vehicle_depth_(ctx));
  }
  void hold(TickContext& ctx) const { depth_setpoint_.set(ctx, depth_(ctx)); }

 private:
  In<double> depth_;
  In<double> vehicle_depth_;
  Out<double> depth_setpoint_;
};
#endif

constexpr double kDegrees = 180 / std::numbers::pi;

// The place a behavior is about and where the vehicle is, as a member of each. The behaviors are
// made once with each of these two, which is the whole difference between a Local and a Global one.
class LocalPlace {
 public:
  LocalPlace(poseidon::Node* node, const std::string& name, const std::string& meaning)
      : place_{node, name, meaning + ", metres north and east", point},
        position_{node, "position", "Where the vehicle is, metres north and east",
                  Ref{"nav.position"}, point} {}

  // From the vehicle to the place, metres north and east.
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

  // The same. It gets more exact as the vehicle comes near.
  [[nodiscard]] LocalPosition2D way(const TickContext& ctx) const {
    return marine::to_local(position_(ctx), place_(ctx));
  }

 private:
  In<GeoPosition2D> place_;
  In<GeoPosition2D> position_;
};

// The ports the three behaviors share, as a member of each: the depth, where the vehicle
// points, what it can do, the current, and the autopilot it steers. A tree can rebind them, for
// example to hold a point relative to a peer.
class Pilot {
 public:
  explicit Pilot(poseidon::Node* node)
      : depth_{node},
        heading_{node, "heading", "Degrees true", Ref{"nav.heading"}, real},
        spec_{node, "spec", "What the vehicle can do", Ref{"platform.spec"}, capable},
        current_{node, "current", "How the water moves, m/s. Not known: taken as still",
                 Ref{"nav.current"}, flow},
        heading_setpoint_{node, "heading_setpoint", "Degrees true", Ref{"autopilot.heading"}},
        speed_setpoint_{node, "speed_setpoint", "m/s", Ref{"autopilot.speed"}},
        warned_{node},
        capped_{node} {}

  // The leg to a point that is so far north and east of the vehicle.
  [[nodiscard]] Leg leg(const TickContext& ctx, const LocalPosition2D& way) const {
    return {.range = std::hypot(way.north, way.east),
            .bearing = std::atan2(way.east, way.north) * kDegrees,
            .climb = depth_.climb(ctx, spec_(ctx))};
  }
  [[nodiscard]] Velocity2D current(const TickContext& ctx) const {
    return current_(ctx).value_or(Velocity2D{});
  }
  // False for a vehicle that loses its rudder and its fins when it stops.
  [[nodiscard]] bool steers_at_rest(const TickContext& ctx) const {
    return spec_(ctx).min_speed == 0;
  }
  // The speed nearest to `speed` that the vehicle steers at. What a behavior plans with: to correct
  // for a current with a speed that the vehicle does not reach corrects too little.
  [[nodiscard]] double reachable(const TickContext& ctx, double speed) const {
    const PlatformSpec& spec = spec_(ctx);
    return std::clamp(speed, spec.min_speed, spec.max_speed);
  }
  // The speed that a mission asks for, or the vehicle's top speed if that is less. The operator is
  // told once in a run: the mission may have been written for a faster vehicle.
  [[nodiscard]] double asked(TickContext& ctx, double speed) {
    const double top = spec_(ctx).max_speed;
    if (speed <= top) {
      return speed;
    }
    if (!*capped_) {
      ctx.fault(std::format("a speed of {} m/s is too fast: this vehicle goes {} m/s at most",
                            speed, top));
    }
    *capped_ = true;
    return top;
  }
  // The radius in metres of the circle the vehicle flies when it turns as it can, at a speed. At
  // speed 0, its tightest.
  [[nodiscard]] double turning_circle(const TickContext& ctx, double speed) const {
    return reachable(ctx, speed) / spec_(ctx).yaw_rate;
  }

  // Metres a second made good along the leg at a speed through the water. Not above 0 when the
  // current is the stronger, or sets the vehicle off the leg faster than it can go.
  [[nodiscard]] double headway(const TickContext& ctx, const Leg& leg, double speed) const {
    speed = reachable(ctx, speed);
    const Set set = set_on(ctx, leg.bearing);
    return std::abs(set.across) < speed
               ? set.along + std::sqrt((speed * speed) - (set.across * set.across))
               : 0;
  }

  struct Circle {
    double radius;
    double speed;  // the one asked for
  };
  // How to fly a circle: the speed, the one asked for or as much slower as the turn needs, and
  // whether the vehicle then stays on it. The turn is the sharpest where the current is astern:
  // there the course turns at (speed + current) / radius, and the heading, crabbed, (speed +
  // current) / speed times as fast.
  struct Circling {
    double speed;
    bool fits;
  };
  [[nodiscard]] Circling circling(const TickContext& ctx, const Circle& circle) const {
    const Velocity2D water = current(ctx);
    const double flow = std::hypot(water.north, water.east);
    const double turn = spec_(ctx).yaw_rate * circle.radius;  // m/s, the fastest in still water
    const double half = (turn / 2) - flow;
    const double root = (half * half) - (flow * flow);
    const bool any = half >= flow;  // else no speed fits
    const double speed =
        reachable(ctx, std::min(circle.speed, any ? half + std::sqrt(root) : turn));
    const double needed = (speed + flow) * (speed + flow) / speed;
    return {.speed = speed, .fits = needed <= turn * (1 + 1e-9)};
  }
  // Whether the current is as strong as the vehicle at that speed, so that it cannot hold a place.
  [[nodiscard]] bool overpowered(const TickContext& ctx, double speed) const {
    const Velocity2D water = current(ctx);
    return std::hypot(water.north, water.east) >= reachable(ctx, speed);
  }
  // Tells the operator, once in a run, that the current wins. The behavior drives on all the same:
  // a tide turns, and heading into it loses the least.
  void warn(TickContext& ctx, std::string_view what) {
    if (!*warned_) {
      ctx.fault(what);
    }
    *warned_ = true;
  }

  // Stops, facing along the leg if the vehicle can turn on the spot.
  void stop(TickContext& ctx, const Leg& leg) const {
    command(ctx, {.heading = leg.bearing, .speed = 0});
  }

  // Makes good a course over the ground, in degrees true: heads up-current of it by as much as the
  // current sets the vehicle off it. A current across it that is faster than `speed` it cannot
  // beat, and heads straight into. Until it points there it goes only as fast as it gains way in
  // that direction, so it does not run far off while it turns.
  void follow(TickContext& ctx, double course, double speed) const {
    speed = reachable(ctx, speed);
    const double heading = crabbed(ctx, course, speed);
    const double gain = std::max(0.0, std::cos((heading - heading_(ctx)) / kDegrees));
    command(ctx, {.heading = heading, .speed = reachable(ctx, speed * gain)});
  }

  // Drives to the leg's end, as much slower than told as it takes to turn onto it: a vehicle that
  // is too fast circles a point beside it forever. One that cannot go slow enough first opens the
  // distance, straight ahead, until the end is outside its turning circle. Then it turns, and
  // passes the end within the radius.
  void drive(TickContext& ctx, const Leg& leg, const Arrival& arrival) const {
    double speed = reachable(ctx, arrival.speed);
    double heading = speed > 0 ? crabbed(ctx, leg.bearing, speed) : leg.bearing;
    const double now = heading_(ctx);
    const double off = std::abs(std::remainder(heading - now, 360)) / kDegrees;
    // An arc that leaves along the bow and ends at the leg's end has a radius of
    // range / (2 sin off). Past 90 degrees the vehicle turns as for 90, to stay near.
    const double across = off < std::numbers::pi / 2 ? std::sin(off) : 1;
    const double needed = 2 * across * turning_circle(ctx, speed);  // the range for this speed
    if (needed > leg.range) {
      speed *= leg.range / needed;
    }
    if (const double slowest = spec_(ctx).min_speed; speed < slowest) {
      speed = slowest;
      const double circle = turning_circle(ctx, speed);
      // From the middle of the turning circle to the leg's end.
      const double ahead = leg.range * std::cos(off);
      const double middle = std::hypot(ahead, circle - (leg.range * std::sin(off)));
      // How near the turn must pass. Less strict once the end is ahead, so that a turn begun is
      // carried through.
      const double miss = ahead > 0 ? 0.75 * arrival.radius : 0;
      heading = middle < circle - miss ? now : heading;
    }
    command(ctx, {.heading = heading, .speed = speed});
  }

 private:
  // The current as a course meets it, m/s: along it, and across it to the right.
  struct Set {
    double along;
    double across;
  };
  [[nodiscard]] Set set_on(const TickContext& ctx, double course) const {
    const Velocity2D water = current(ctx);
    const double way = course / kDegrees;
    return {.along = (water.north * std::cos(way)) + (water.east * std::sin(way)),
            .across = (water.east * std::cos(way)) - (water.north * std::sin(way))};
  }
  // The heading that makes good a course.
  [[nodiscard]] double crabbed(const TickContext& ctx, double course, double speed) const {
    const double sine = std::clamp(set_on(ctx, course).across / speed, -1.0, 1.0);
    return course - (std::asin(sine) * kDegrees);
  }
  struct Setpoints {
    double heading;
    double speed;
  };
  void command(TickContext& ctx, const Setpoints& wanted) const {
    heading_setpoint_.set(ctx, wanted.heading - (360 * std::floor(wanted.heading / 360)));
    speed_setpoint_.set(ctx, wanted.speed);
    depth_.hold(ctx);
  }

  Depth depth_;
  In<double> heading_;
  In<PlatformSpec> spec_;
  In<std::optional<Velocity2D>> current_;
  Out<double> heading_setpoint_;
  Out<double> speed_setpoint_;
  State<bool> warned_;  // of the current
  State<bool> capped_;  // and of a speed above the top
};

// Metres off its depth at which a vehicle is still at it.
constexpr double kAtDepth = 1;

// Drives at the target and succeeds within `radius` of it over the ground, and in depth within
// `radius` or 1 m, whichever is less. Over the target but not yet at its depth, it stops and waits
// for the dive, or circles if it needs way on to dive.
template <class Place>
class MoveToWaypoint : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const Leg leg = pilot_.leg(ctx, target_.way(ctx));
    const double radius = radius_(ctx);
    if (leg.range <= radius && leg.climb <= std::min(radius, kAtDepth)) {
      return Status::Success;
    }
    const double speed = pilot_.asked(ctx, speed_(ctx));
    if (leg.range > radius && pilot_.headway(ctx, leg, speed) <= 0) {
      pilot_.warn(ctx, "the current is too strong to reach the target at this speed");
    }
    pilot_.drive(ctx, leg, {.speed = leg.range > radius ? speed : 0, .radius = radius});
    return Status::Running;
  }

 private:
  Place target_{this, "target", "Where to go"};
  In<double> radius_{this, "radius", "How close counts as there, metres. In depth, 1 at most", 2.0,
                     above_zero};
  In<double> speed_{this, "speed", "m/s, kept between the vehicle's slowest and its top speed", 1.0,
                    above_zero};
  Pilot pilot_{this};
};

// Costs nothing while the vehicle is inside the area. Once the current has carried it out, drives
// toward a point half way up-current of the center and lets go within half the radius of it, so
// that it coasts and drifts over the center. A vehicle that needs way on to dive also drives until
// it is at its depth. Never finishes: bound it with a Timeout.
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
    const double speed = pilot_.asked(ctx, speed_(ctx));
    if (pilot_.overpowered(ctx, speed)) {
      pilot_.warn(ctx, "the current is too strong to come back to the area at this speed");
    }
    if (*returning_) {
      pilot_.drive(ctx, leg, {.speed = speed, .radius = close});
    } else {
      pilot_.stop(ctx, leg);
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

// Circles the center slowly, which is the cheap way to hold a position while keeping steerage.
// Fails on a circle tighter than the vehicle can turn. Never finishes: bound it with a Timeout.
template <class Place>
class Loiter : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const double radius = radius_(ctx);
    const double tightest = pilot_.turning_circle(ctx, 0);
    if (tightest > radius) {
      // The next tenth above, so that the radius it names is one that fits.
      throw std::runtime_error(
          std::format("a radius of {} m is too tight: this vehicle needs at least {:.1f} m to turn",
                      radius, (std::floor(tightest * 10) + 1) / 10));
    }
    const double asked = pilot_.asked(ctx, speed_(ctx));
    const auto [speed, fits] = pilot_.circling(ctx, {.radius = radius, .speed = asked});
    // By the speed asked for: one slowed down for a small circle is not the current's fault.
    if (pilot_.overpowered(ctx, asked)) {
      pilot_.warn(ctx, "the current is too strong to hold the circle at this speed");
    } else if (!fits) {
      pilot_.warn(
          ctx,
          "the vehicle cannot turn tight enough for this circle in this current: make it wider");
    }
    const Leg leg = pilot_.leg(ctx, center_.way(ctx));
    // On the circle it flies the tangent. Off it, it leans in or out, in proportion, up to
    // straight at the center from two radii away and straight away from it at the center.
    const double lean = (2 - std::clamp(leg.range / radius, 0.0, 2.0)) * 90;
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

// The guard for a mission: true while the platform follows the setpoints and has more than
// `reserve` of its battery. Put it first in a Sequence without memory, so it is asked every tick.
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
