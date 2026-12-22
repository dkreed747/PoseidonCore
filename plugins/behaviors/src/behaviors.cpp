#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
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
  void hold(TickContext& ctx) const { depth_setpoint_.set(ctx, depth_(ctx)); }

 private:
  In<double> depth_;
  In<double> vehicle_depth_;
  Out<double> depth_setpoint_;
};
#endif

// The ports the three behaviors share, as a member of each: the depth, where the vehicle is and
// points, and the autopilot it steers. A tree can rebind them, for example to hold a point relative
// to a peer.
class Pilot {
 public:
  explicit Pilot(poseidon::Node* node)
      : depth_{node},
        position_{node, "position", "Where the vehicle is, metres north and east",
                  Ref{"nav.position"}, point},
        heading_{node, "heading", "Degrees true", Ref{"nav.heading"}, real},
        heading_setpoint_{node, "heading_setpoint", "Degrees true", Ref{"autopilot.heading"}},
        speed_setpoint_{node, "speed_setpoint", "m/s", Ref{"autopilot.speed"}} {}

  [[nodiscard]] Leg leg_to(const TickContext& ctx, const LocalPosition2D& there) const {
    const LocalPosition2D here = position_(ctx);
    const double north = there.north - here.north;
    const double east = there.east - here.east;
    return {.range = std::hypot(north, east),
            .bearing = std::atan2(east, north) * 180 / std::numbers::pi,
            .climb = depth_.climb(ctx)};
  }
  // Commands the autopilot along the leg's bearing, at the depth to be at. Full speed only dead
  // ahead: it tapers to a turn on the spot from 45 degrees off, so a vehicle that turns slowly
  // cannot circle a point it is close to.
  void steer(TickContext& ctx, const Leg& leg, double speed) const {
    const double off = std::abs(std::remainder(leg.bearing - heading_(ctx), 360));
    heading_setpoint_.set(ctx, leg.bearing - (360 * std::floor(leg.bearing / 360)));
    speed_setpoint_.set(ctx, speed * std::max(0.0, 1 - (off / 45)));
    depth_.hold(ctx);
  }

 private:
  Depth depth_;
  In<LocalPosition2D> position_;
  In<double> heading_;
  Out<double> heading_setpoint_;
  Out<double> speed_setpoint_;
};

// Drives at the target and succeeds within `radius` of it, over the ground and in depth. Over the
// target but not yet at its depth, it stops and waits for the dive.
class MoveToWaypoint : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const Leg leg = pilot_.leg_to(ctx, target_(ctx));
    const double radius = radius_(ctx);
    if (leg.range <= radius && leg.climb <= radius) {
      return Status::Success;
    }
    pilot_.steer(ctx, leg, leg.range > radius ? speed_(ctx) : 0);
    return Status::Running;
  }

 private:
  In<LocalPosition2D> target_{this, "target", "Where to go, metres north and east", point};
  In<double> radius_{this, "radius", "How close counts as there, metres", 2.0, above_zero};
  In<double> speed_{this, "speed", "m/s", 1.0, above_zero};
  Pilot pilot_{this};
};

// Costs nothing while the vehicle is inside the area. Once the current has carried it out, drives
// back to half the radius and lets go again. Never finishes: bound it with a Timeout.
class Drift : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const Leg leg = pilot_.leg_to(ctx, center_(ctx));
    const double radius = radius_(ctx);
    *returning_ = leg.range > (*returning_ ? radius / 2 : radius);
    pilot_.steer(ctx, leg, *returning_ ? speed_(ctx) : 0);
    return Status::Running;
  }

 private:
  In<LocalPosition2D> center_{this, "center", "The middle of the area, metres north and east",
                              point};
  In<double> radius_{this, "radius", "The area's radius, metres", above_zero};
  In<double> speed_{this, "speed", "For the drive back, m/s", 1.0, above_zero};
  Pilot pilot_{this};
  State<bool> returning_{this};
};

// Circles the center clockwise, slowly, which is the cheap way to hold a position while keeping
// steerage. Never finishes: bound it with a Timeout.
class Loiter : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    Leg leg = pilot_.leg_to(ctx, center_(ctx));
    // On the circle it flies the tangent. Off it, it leans in or out, in proportion, up to
    // straight at the center from two radii away and straight away from it at the center.
    leg.bearing += (std::clamp(leg.range / radius_(ctx), 0.0, 2.0) - 2) * 90;
    pilot_.steer(ctx, leg, speed_(ctx));
    return Status::Running;
  }

 private:
  In<LocalPosition2D> center_{this, "center", "The middle of the area, metres north and east",
                              point};
  In<double> radius_{this, "radius", "The circle's radius, metres", 10.0, above_zero};
  In<double> speed_{this, "speed", "m/s", 0.5, above_zero};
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
  registry.add<Drift>("Drift", "Drifts inside an area and drives back in when carried out of it.");
  registry.add<Loiter>("Loiter", "Circles a point slowly to hold position at low power.");
  registry.add<PlatformReady>(
      "PlatformReady",
      "Fails once the platform takes control or the battery is down to a reserve.");
}
