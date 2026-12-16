#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>
#include <vector>

#include "poseidon/registry.hpp"

// Three ways to move a vehicle, written against the platform profile only, so they run on the
// simulator, HoloOcean and hardware alike. None writes a setpoint when it stops: the profile's
// failsafes are the stop.
namespace {
using poseidon::Status;
using poseidon::TickContext;
using poseidon::Type;
using poseidon::type_of;
using poseidon::Value;
using poseidon::Vec;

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
  const Vec& vec = from_value<Vec>(value);
  const bool fits =
      vec.size() == 3 && std::ranges::all_of(vec, [](double each) { return std::isfinite(each); });
  return fits ? "" : "[north, east, depth] in real numbers";
}
// A share of the battery.
std::string_view fraction(const Value& value) {
  const double number = std::get<double>(value);
  return number >= 0 && number <= 1 ? "" : "from 0 to 1";
}
// A point the vehicle can be sent to.
std::string_view place(const Value& value) {
  const std::string_view wanted = point(value);
  return wanted.empty() && from_value<Vec>(value)[2] < 0 ? "at or below the surface" : wanted;
}

// The way from the vehicle to a point.
struct Leg {
  double range;    // over the ground, metres
  double bearing;  // degrees true
  double climb;    // depth still to change, metres, never negative
  double depth;    // of the point
};

Leg leg_to(const TickContext& ctx, std::string_view port) {
  const Vec here = ctx.get<Vec>("position");
  const Vec there = ctx.get<Vec>(port);
  const double north = there[0] - here[0];
  const double east = there[1] - here[1];
  return {.range = std::hypot(north, east),
          .bearing = std::atan2(east, north) * 180 / std::numbers::pi,
          .climb = std::abs(there[2] - here[2]),
          .depth = there[2]};
}

// Commands the autopilot along the leg's bearing, at the leg's depth. Full speed only dead
// ahead: it tapers to a turn on the spot from 45 degrees off, so a vehicle that turns slowly
// cannot circle a point it is close to.
void steer(TickContext& ctx, const Leg& leg, double speed) {
  const auto heading = ctx.get<double>("heading");
  const double off = std::abs(std::remainder(leg.bearing - heading, 360));
  ctx.output("heading_setpoint", leg.bearing - (360 * std::floor(leg.bearing / 360)));
  ctx.output("speed_setpoint", speed * std::max(0.0, 1 - (off / 45)));
  ctx.output("depth_setpoint", leg.depth);
}

// Drives at the target and succeeds within `radius` of it, over the ground and in depth. Over the
// target but not yet at its depth, it stops and waits for the dive.
class MoveToWaypoint : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    const Leg leg = leg_to(ctx, "target");
    const auto radius = ctx.get<double>("radius");
    const auto speed = ctx.get<double>("speed");
    if (leg.range <= radius && leg.climb <= radius) {
      return Status::Success;
    }
    steer(ctx, leg, leg.range > radius ? speed : 0);
    return Status::Running;
  }
};

// Costs nothing while the vehicle is inside the area. Once the current has carried it out, drives
// back to half the radius and lets go again. Never finishes: bound it with a Timeout.
class Drift : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    const Leg leg = leg_to(ctx, "center");
    const auto radius = ctx.get<double>("radius");
    const auto speed = ctx.get<double>("speed");
    returning_ = leg.range > (returning_ ? radius / 2 : radius);
    steer(ctx, leg, returning_ ? speed : 0);
    return Status::Running;
  }
  void stop(TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { returning_ = false; }

 private:
  bool returning_ = false;
};

// Circles the center clockwise, slowly, which is the cheap way to hold a position while keeping
// steerage. Never finishes: bound it with a Timeout.
class Loiter : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    Leg leg = leg_to(ctx, "center");
    const auto radius = ctx.get<double>("radius");
    // On the circle it flies the tangent. Off it, it leans in or out, in proportion, up to
    // straight at the center from two radii away and straight away from it at the center.
    leg.bearing += (std::clamp(leg.range / radius, 0.0, 2.0) - 2) * 90;
    steer(ctx, leg, ctx.get<double>("speed"));
    return Status::Running;
  }
};

// The guard for a mission: true while the platform follows the setpoints and has more than
// `reserve` of its battery. Put it first in a Sequence without memory, so it is asked every tick.
class PlatformReady : public poseidon::Condition {
 public:
  bool evaluate(TickContext& ctx) override {
    return ctx.get<bool>("engaged") && ctx.get<double>("battery") > ctx.get<double>("reserve");
  }
};

// A behavior's own ports, then the ones all three share: where the vehicle is and points, and the
// autopilot it steers. A tree can rebind them, for example to hold a point relative to a peer.
std::vector<poseidon::Port> with_platform(std::vector<poseidon::Port> ports) {
  using poseidon::out;
  using poseidon::Ref;
  ports.insert(
      ports.end(),
      {in("position", type_of<Vec>(), "[north, east, depth], metres", Ref{"nav.position"}, point),
       in("heading", Type::Float, "Degrees true", Ref{"nav.heading"}, real),
       out("heading_setpoint", Type::Float, "Degrees true", Ref{"autopilot.heading"}),
       out("speed_setpoint", Type::Float, "m/s", Ref{"autopilot.speed"}),
       out("depth_setpoint", Type::Float, "Metres", Ref{"autopilot.depth"})});
  return ports;
}
}  // namespace

POSEIDON_PLUGIN(registry) {
  using poseidon::in;
  using poseidon::Kind;
  registry.add(
      {.name = "MoveToWaypoint",
       .kind = Kind::Action,
       .description = "Drives to a point and succeeds within radius of it.",
       .ports = with_platform(
           {in("target", type_of<Vec>(), "[north, east, depth], metres", {}, place),
            in("radius", Type::Float, "How close counts as there, metres", 2.0, above_zero),
            in("speed", Type::Float, "m/s", 1.0, above_zero)}),
       .make = poseidon::make<MoveToWaypoint>});
  registry.add({.name = "Drift",
                .kind = Kind::Action,
                .description = "Drifts inside an area and drives back in when carried out of it.",
                .ports = with_platform(
                    {in("center", type_of<Vec>(), "[north, east, depth], metres", {}, place),
                     in("radius", Type::Float, "The area's radius, metres", {}, above_zero),
                     in("speed", Type::Float, "For the drive back, m/s", 1.0, above_zero)}),
                .make = poseidon::make<Drift>});
  registry.add({.name = "Loiter",
                .kind = Kind::Action,
                .description = "Circles a point slowly to hold position at low power.",
                .ports = with_platform(
                    {in("center", type_of<Vec>(), "[north, east, depth], metres", {}, place),
                     in("radius", Type::Float, "The circle's radius, metres", 10.0, above_zero),
                     in("speed", Type::Float, "m/s", 0.5, above_zero)}),
                .make = poseidon::make<Loiter>});
  registry.add(
      {.name = "PlatformReady",
       .kind = Kind::Condition,
       .description = "Fails once the platform takes control or the battery is down to a reserve.",
       .ports = {in("reserve", Type::Float, "Charge to keep, 0 to 1", 0.0, fraction),
                 in("engaged", Type::Bool, "", poseidon::Ref{"autopilot.engaged"}),
                 in("battery", Type::Float, "Charge left, 0 to 1",
                    poseidon::Ref{"engineering.battery"})},
       .make = poseidon::make<PlatformReady>});
}
