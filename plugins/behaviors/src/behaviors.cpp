#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <stdexcept>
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
using marine::LocalPosition2D;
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
  return std::isfinite(given.north) && std::isfinite(given.east) ? "" : "a point in real numbers";
}
std::string_view not_negative(const Value& value) {
  const double number = std::get<double>(value);
  return std::isfinite(number) && number >= 0 ? "" : "zero or more";
}
std::string_view flow(const Value& value) {
  const auto given = from_value<std::optional<Velocity2D>>(value).value_or(Velocity2D{});
  return std::isfinite(given.north) && std::isfinite(given.east) ? "" : "in real numbers";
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

// Metres off its depth at which a vehicle is still at it.
constexpr double kAtDepth = 1;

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
  [[nodiscard]] double climb(const TickContext& ctx) const { return depth_(ctx).value_or(0); }
  [[nodiscard]] bool under_water(const TickContext& ctx) const { return climb(ctx) > 0; }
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
  // Metres still to change, never negative.
  [[nodiscard]] double climb(const TickContext& ctx) const {
    return std::abs(depth_(ctx) - vehicle_depth_(ctx));
  }
  // Whether a vehicle at the surface is not at this depth.
  [[nodiscard]] bool under_water(const TickContext& ctx) const { return depth_(ctx) > kAtDepth; }
  void hold(TickContext& ctx) const { depth_setpoint_.set(ctx, depth_(ctx)); }

 private:
  In<double> depth_;
  In<double> vehicle_depth_;
  Out<double> depth_setpoint_;
};
#endif

constexpr double kDegrees = 180 / std::numbers::pi;

// The ports the three behaviors share, as a member of each: the depth, where the vehicle is and
// points, how it turns, the current, and the autopilot it steers. A tree can rebind them, for
// example to hold a point relative to a peer.
class Pilot {
 public:
  explicit Pilot(poseidon::Node* node)
      : depth_{node},
        position_{node, "position", "Where the vehicle is, metres north and east",
                  Ref{"nav.position"}, point},
        heading_{node, "heading", "Degrees true", Ref{"nav.heading"}, real},
        min_speed_{node, "min_speed", "The slowest the vehicle steers at, m/s",
                   Ref{"autopilot.min_speed"}, not_negative},
        turn_rate_{node, "turn_rate", "How fast it turns, degrees/s", Ref{"autopilot.turn_rate"},
                   above_zero},
        current_{node, "current", "How the water moves, m/s. Not known: taken as still",
                 Ref{"nav.current"}, flow},
        heading_setpoint_{node, "heading_setpoint", "Degrees true", Ref{"autopilot.heading"}},
        speed_setpoint_{node, "speed_setpoint", "m/s", Ref{"autopilot.speed"}},
        warned_{node} {}

  [[nodiscard]] Leg leg_to(const TickContext& ctx, const LocalPosition2D& there) const {
    const LocalPosition2D here = position_(ctx);
    const double north = there.north - here.north;
    const double east = there.east - here.east;
    return {.range = std::hypot(north, east),
            .bearing = std::atan2(east, north) * kDegrees,
            .climb = depth_.climb(ctx)};
  }
  [[nodiscard]] Velocity2D current(const TickContext& ctx) const {
    return current_(ctx).value_or(Velocity2D{});
  }
  // Of the current, m/s.
  [[nodiscard]] double strength(const TickContext& ctx) const {
    const Velocity2D water = current(ctx);
    return std::hypot(water.north, water.east);
  }
  // False for a vehicle that loses its rudder and its fins when it stops.
  [[nodiscard]] bool steers_at_rest(const TickContext& ctx) const { return min_speed_(ctx) == 0; }
  // Whether the vehicle is at its depth with its propeller off. One that steers only under way is
  // taken to float up when it stops.
  [[nodiscard]] bool rests(const TickContext& ctx) const {
    return steers_at_rest(ctx) || !depth_.under_water(ctx);
  }
  // The radius in metres of the circle the vehicle flies when it turns as it can, at a speed. At
  // speed 0, its tightest.
  [[nodiscard]] double turning_circle(const TickContext& ctx, double speed) const {
    return std::max(speed, min_speed_(ctx)) / (turn_rate_(ctx) / kDegrees);
  }

  // Metres a second made good along the leg at a speed through the water. Not above 0 when the
  // current is the stronger, or sets the vehicle off the leg faster than it can go.
  [[nodiscard]] double headway(const TickContext& ctx, const Leg& leg, double speed) const {
    speed = std::max(speed, min_speed_(ctx));
    const Set set = set_on(ctx, leg.bearing);
    return std::abs(set.across) < speed
               ? set.along + std::sqrt((speed * speed) - (set.across * set.across))
               : 0;
  }

  // The radius in metres of the tightest circle over the ground that the vehicle stays on at a
  // speed in this current. The turn is the sharpest where the current is astern: there the course
  // turns at (speed + current) / radius, and the heading, crabbed, (speed + current) / speed times
  // as fast.
  [[nodiscard]] double tightest_circle(const TickContext& ctx, double speed) const {
    speed = std::max(speed, min_speed_(ctx));
    const double fastest = speed + strength(ctx);
    return fastest * fastest / speed / (turn_rate_(ctx) / kDegrees);
  }
  // Whether the current is as strong as the vehicle at that speed, so that it cannot hold a place.
  [[nodiscard]] bool overpowered(const TickContext& ctx, double speed) const {
    return strength(ctx) >= std::max(speed, min_speed_(ctx));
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

  struct Circle {
    LocalPosition2D center;
    double radius = 0;
    double speed = 0;  // or as much slower as the turn needs
    bool clockwise = true;
  };
  // Fails the behavior if the vehicle cannot turn in a circle of that radius in still water.
  void require_room(const TickContext& ctx, double radius) const {
    const double tightest = turning_circle(ctx, 0);
    if (tightest > radius) {  // rounded up, so that the number it gives will do
      throw std::runtime_error(
          std::format("a circle of {} m is too tight: this vehicle needs {:.1f} m to turn", radius,
                      std::ceil(tightest * 10) / 10));
    }
  }
  // Flies a circle that the vehicle has room for, and comes to it from anywhere.
  void circle(TickContext& ctx, const Circle& circle) {
    const double speed = speed_on(ctx, circle);
    if (tightest_circle(ctx, speed) > circle.radius * (1 + 1e-9)) {
      warn(ctx,
           "the vehicle cannot turn tight enough for this circle in this current: make it wider");
    }
    const Leg leg = leg_to(ctx, circle.center);
    // On the circle it flies the tangent. Off it, it leans in or out, in proportion, up to
    // straight at the center from two radii away and straight away from it at the center.
    const double lean = (2 - std::clamp(leg.range / circle.radius, 0.0, 2.0)) * 90;
    follow(ctx, leg.bearing + (circle.clockwise ? -lean : lean), speed);
  }

  // Makes good a course over the ground, in degrees true: heads up-current of it by as much as the
  // current sets the vehicle off it. A current across it that is faster than `speed` it cannot
  // beat, and heads straight into. Until it points there it goes only as fast as it gains way in
  // that direction, so it does not run far off while it turns.
  void follow(TickContext& ctx, double course, double speed) const {
    speed = std::max(speed, min_speed_(ctx));
    const double heading = crabbed(ctx, course, speed);
    const double gain = std::max(0.0, std::cos((heading - heading_(ctx)) / kDegrees));
    command(ctx, {.heading = heading, .speed = std::max(speed * gain, min_speed_(ctx))});
  }

  // Drives to the leg's end, as much slower than told as it takes to turn onto it: a vehicle that
  // is too fast circles a point beside it forever. One that cannot go slow enough first opens the
  // distance, straight ahead, until the end is outside its turning circle. Then it turns, and
  // passes the end within the radius.
  void drive(TickContext& ctx, const Leg& leg, const Arrival& arrival) const {
    double speed = std::max(arrival.speed, min_speed_(ctx));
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
    if (speed < min_speed_(ctx)) {
      speed = min_speed_(ctx);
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
  // The circle's speed, or the fastest below it whose tightest circle is no wider than this one.
  [[nodiscard]] double speed_on(const TickContext& ctx, const Circle& circle) const {
    const double flow = strength(ctx);
    const double turn =
        turn_rate_(ctx) / kDegrees * circle.radius;  // m/s, the fastest in still water
    const double half = (turn / 2) - flow;
    const double root = (half * half) - (flow * flow);
    const bool any = half >= flow;  // else no speed fits
    return std::max(std::min(circle.speed, any ? half + std::sqrt(root) : turn), min_speed_(ctx));
  }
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
  In<LocalPosition2D> position_;
  In<double> heading_;
  In<double> min_speed_;
  In<double> turn_rate_;
  In<std::optional<Velocity2D>> current_;
  Out<double> heading_setpoint_;
  Out<double> speed_setpoint_;
  State<bool> warned_;
};

// Drives at the target and succeeds within `radius` of it over the ground, and in depth within
// `radius` or 1 m, whichever is less. Over the target but not yet at its depth, it stops and waits
// for the dive, or circles if it needs way on to dive.
class MoveToWaypoint : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const Leg leg = pilot_.leg_to(ctx, target_(ctx));
    const double radius = radius_(ctx);
    if (leg.range <= radius && leg.climb <= std::min(radius, kAtDepth)) {
      return Status::Success;
    }
    if (leg.range > radius && pilot_.headway(ctx, leg, speed_(ctx)) <= 0) {
      pilot_.warn(ctx, "the current is too strong to reach the target at this speed");
    }
    pilot_.drive(ctx, leg, {.speed = leg.range > radius ? speed_(ctx) : 0, .radius = radius});
    return Status::Running;
  }

 private:
  In<LocalPosition2D> target_{this, "target", "Where to go, metres north and east", point};
  In<double> radius_{this, "radius", "How close counts as there, metres. In depth, 1 at most", 2.0,
                     above_zero};
  In<double> speed_{this, "speed", "m/s. Never below the vehicle's slowest", 1.0, above_zero};
  Pilot pilot_{this};
};

// Costs nothing while the vehicle is inside the area. Once the current has carried it out, drives
// toward a point half way up-current of the center and lets go within half the radius of it, so
// that it coasts and drifts over the center. A vehicle that floats up when it stops circles inside
// the area instead, or at the surface drives until it is up. Never finishes: bound it with a
// Timeout.
class Drift : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    if (pilot_.overpowered(ctx, speed_(ctx))) {
      pilot_.warn(ctx, "the current is too strong to come back to the area at this speed");
    }
    if (pilot_.rests(ctx)) {
      drift(ctx);
    } else {
      circle(ctx);
    }
    return Status::Running;
  }

 private:
  void drift(TickContext& ctx) {
    const LocalPosition2D center = center_(ctx);
    const double radius = radius_(ctx);
    const Velocity2D water = pilot_.current(ctx);
    const double strength = pilot_.strength(ctx);
    const double ahead = strength > 0 ? radius / 2 / strength : 0;
    const Leg leg = pilot_.leg_to(ctx, {.north = center.north - (water.north * ahead),
                                        .east = center.east - (water.east * ahead)});
    const double close = radius / 2;
    const bool dive = !pilot_.steers_at_rest(ctx) && leg.climb > kAtDepth;
    *returning_ =
        dive || (*returning_ ? leg.range > close : pilot_.leg_to(ctx, center).range > radius);
    if (*returning_) {
      pilot_.drive(ctx, leg, {.speed = speed_(ctx), .radius = close});
    } else {
      pilot_.stop(ctx, leg);
    }
  }
  // As slowly as the vehicle steers, unless the current is faster than that. Half way out, or as
  // much wider as it needs to turn. From far outside it first drives near. It does
  // not drive all the way: its turn onto the circle would take it out of a small area again.
  void circle(TickContext& ctx) {
    const LocalPosition2D center = center_(ctx);
    const double radius = radius_(ctx);
    pilot_.require_room(ctx, radius);
    const Leg leg = pilot_.leg_to(ctx, center);
    if (leg.range > 2 * radius) {
      pilot_.drive(ctx, leg, {.speed = speed_(ctx), .radius = radius});
      return;
    }
    const double speed = pilot_.overpowered(ctx, 0) ? speed_(ctx) : 0;
    pilot_.circle(ctx,
                  {.center = center,
                   .radius = std::clamp(pilot_.tightest_circle(ctx, speed), radius / 2, radius),
                   .speed = speed,
                   .clockwise = true});
  }

  In<LocalPosition2D> center_{this, "center", "The middle of the area, metres north and east",
                              point};
  In<double> radius_{this, "radius", "The area's radius, metres", above_zero};
  In<double> speed_{this, "speed", "For the drive back, m/s. Never below the vehicle's slowest",
                    1.0, above_zero};
  Pilot pilot_{this};
  State<bool> returning_{this};
};

// Circles the center slowly, which is the cheap way to hold a position while keeping steerage.
// Fails on a circle tighter than the vehicle can turn. Never finishes: bound it with a Timeout.
class Loiter : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    // By the speed asked for: one slowed down for a small circle is not the current's fault.
    if (pilot_.overpowered(ctx, speed_(ctx))) {
      pilot_.warn(ctx, "the current is too strong to hold the circle at this speed");
    }
    pilot_.require_room(ctx, radius_(ctx));
    pilot_.circle(ctx, {.center = center_(ctx),
                        .radius = radius_(ctx),
                        .speed = speed_(ctx),
                        .clockwise = clockwise_(ctx)});
    return Status::Running;
  }

 private:
  In<LocalPosition2D> center_{this, "center", "The middle of the area, metres north and east",
                              point};
  In<double> radius_{this, "radius", "The circle's radius, metres", 10.0, above_zero};
  In<double> speed_{this, "speed",
                    "m/s. Slower if the vehicle cannot turn that tight, never below its slowest",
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
  registry.add<MoveToWaypoint>("MoveToWaypoint",
                               "Drives to a point and succeeds within radius of it.");
  registry.add<Drift>(
      "Drift",
      "Drifts inside an area and drives back in when carried out of it. Under water, a "
      "vehicle that floats up when it stops circles there.");
  registry.add<Loiter>("Loiter", "Circles a point slowly to hold position at low power.");
  registry.add<PlatformReady>(
      "PlatformReady",
      "Fails once the platform takes control or the battery is down to a reserve.");
}
