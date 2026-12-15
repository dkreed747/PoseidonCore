#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/registry.hpp"

// Three ways to move a vehicle, written against the platform profile only, so they run on the
// simulator, HoloOcean and hardware alike. None writes a setpoint when it stops: the profile's
// failsafes are the stop. A bad input fails the node before any setpoint is built from it.
namespace {
using poseidon::Status;
using poseidon::TickContext;
using poseidon::Type;
using poseidon::Vec;

[[noreturn]] void refuse(std::string_view port, std::string_view wanted) {
  throw std::runtime_error("input port '" + std::string{port} + "' must be " + std::string{wanted});
}

// A distance or a speed: a real number above zero.
double positive(const TickContext& ctx, std::string_view port) {
  const auto value = ctx.get<double>(port);
  if (!std::isfinite(value) || value <= 0) {
    refuse(port, "a number above zero");
  }
  return value;
}

Vec point(const TickContext& ctx, std::string_view port) {
  Vec value = ctx.get<Vec>(port);
  if (value.size() != 3 ||
      !std::ranges::all_of(value, [](double each) { return std::isfinite(each); })) {
    refuse(port, "[north, east, depth] in real numbers");
  }
  return value;
}

// The way from the vehicle to a point.
struct Leg {
  double range;    // over the ground, metres
  double bearing;  // degrees true
  double climb;    // depth still to change, metres, never negative
  double depth;    // of the point
};

Leg leg_to(const TickContext& ctx, std::string_view port) {
  const Vec here = point(ctx, "position");
  const Vec there = point(ctx, port);
  const double north = there[0] - here[0];
  const double east = there[1] - here[1];
  return {.range = std::hypot(north, east),
          .bearing = std::atan2(east, north) * 180 / std::numbers::pi,
          .climb = std::abs(there[2] - here[2]),
          .depth = there[2]};
}

// Commands the autopilot along the leg's bearing, at the leg's depth.
void steer(TickContext& ctx, const Leg& leg, double speed) {
  ctx.output("heading_setpoint", leg.bearing - (360 * std::floor(leg.bearing / 360)));
  ctx.output("speed_setpoint", speed);
  ctx.output("depth_setpoint", leg.depth);
}

// Drives at the target and succeeds within `radius` of it, over the ground and in depth. Over the
// target but not yet at its depth, it stops and waits for the dive.
class MoveToWaypoint : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    const Leg leg = leg_to(ctx, "target");
    const double radius = positive(ctx, "radius");
    const double speed = positive(ctx, "speed");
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
    const double radius = positive(ctx, "radius");
    const double speed = positive(ctx, "speed");
    returning_ = leg.range > (returning_ ? radius / 2 : radius);
    steer(ctx, leg, returning_ ? speed : 0);
    return Status::Running;
  }

 private:
  bool returning_ = false;  // kept across a preemption, so a return cut short is finished
};

// Circles the center clockwise, slowly, which is the cheap way to hold a position while keeping
// steerage. Never finishes: bound it with a Timeout.
class Loiter : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    Leg leg = leg_to(ctx, "center");
    const double radius = positive(ctx, "radius");
    // On the circle it flies the tangent. Off it, it leans in or out, in proportion, up to
    // straight at the center from two radii away and straight away from it at the center.
    leg.bearing += (std::clamp(leg.range / radius, 0.0, 2.0) - 2) * 90;
    steer(ctx, leg, positive(ctx, "speed"));
    return Status::Running;
  }
};

// A behavior's own ports, then the ones all three share: where the vehicle is and the autopilot
// it steers. A tree can rebind them, for example to hold a point relative to a peer.
std::vector<poseidon::Port> with_platform(std::vector<poseidon::Port> ports) {
  using poseidon::out;
  using poseidon::Ref;
  ports.insert(ports.end(),
               {in("position", Type::Vec, "[north, east, depth], metres", Ref{"nav.position"}),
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
       .ports = with_platform({in("target", Type::Vec, "[north, east, depth], metres"),
                               in("radius", Type::Float, "How close counts as there, metres", 2.0),
                               in("speed", Type::Float, "m/s", 1.0)}),
       .make = poseidon::make<MoveToWaypoint>});
  registry.add({.name = "Drift",
                .kind = Kind::Action,
                .description = "Drifts inside an area and drives back in when carried out of it.",
                .ports = with_platform({in("center", Type::Vec, "[north, east, depth], metres"),
                                        in("radius", Type::Float, "The area's radius, metres"),
                                        in("speed", Type::Float, "For the drive back, m/s", 1.0)}),
                .make = poseidon::make<Drift>});
  registry.add(
      {.name = "Loiter",
       .kind = Kind::Action,
       .description = "Circles a point slowly to hold position at low power.",
       .ports = with_platform({in("center", Type::Vec, "[north, east, depth], metres"),
                               in("radius", Type::Float, "The circle's radius, metres", 10.0),
                               in("speed", Type::Float, "m/s", 0.5)}),
       .make = poseidon::make<Loiter>});
}
