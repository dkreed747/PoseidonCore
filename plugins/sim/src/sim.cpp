#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "poseidon/registry.hpp"
#include "sim/link.hpp"
#include "sim/target.hpp"
#include "uuv/platform.hpp"

namespace {
// The one source is two vehicles: an underwater one and, built with POSEIDON_SURFACE, one on the
// surface, which has no depth to set, report or command.
#ifdef POSEIDON_SURFACE
constexpr bool kDives = false;
#else
constexpr bool kDives = true;
#endif

using marine::GeoPosition2D;
using marine::LocalPosition2D;
using marine::VehicleType;
using poseidon::Value;
using Floats = std::vector<double>;

constexpr double kDegree = std::numbers::pi / 180;  // in radians

// Every setting and its default. Anything else, or a value of another type, is refused.
poseidon::Settings defaults() {
  poseidon::Settings all{
      {"start", LocalPosition2D{}},  // where the vehicle is at first
      {"geo_origin", Value{}},       // where on the Earth the local frame's zero is, if known

      {"heading", 0.0},            // degrees true
      {"current", Floats{0, 0}},   // ocean current [north, east], m/s
      {"max_speed", 2.0},          // m/s through the water
      {"acceleration", 0.5},       // m/s^2
      {"min_speed", 0.0},          // m/s: slower than this it neither turns nor dives
      {"yaw_rate", 10 * kDegree},  // radians/s
      {"battery", 1.0},            // starting charge, 0 to 1
      {"battery_wh", 500.0},       // capacity
      {"hotel_w", 20.0},           // drawn all the time
      {"payload_w", 30.0},         // drawn while the payload is on
      {"propulsion_w", 100.0},     // drawn at 1 m/s. Grows with speed cubed, so slow is cheap
      {"stop_at", 0.0},            // seconds: when the operator stops the vehicle. 0: never

      {"target", Value{}},      // a vessel that no Core drives: sim::Target. Nothing: there is none
      {"detector_range", 0.0},  // how far the vehicle sees it, metres. 0: it has no detector
  };
  if (kDives) {
    all.emplace("depth", 0.0);        // how deep it is at first, metres
    all.emplace("max_depth", 100.0);  // metres: the deepest it goes, whatever it is told
    all.emplace("dive_rate", 0.5);    // m/s
    all.emplace("rise_rate", 0.0);    // m/s: how fast it floats up while slower than min_speed
  }
  return all;
}

// A setting's type: a number, but for four.
poseidon::Type type_of_setting(std::string_view name) {
  if (name == "start") {
    return poseidon::type_of<LocalPosition2D>();
  }
  if (name == "geo_origin") {
    return poseidon::type_of<GeoPosition2D>();
  }
  if (name == "target") {
    return poseidon::type_of<sim::Target>();
  }
  return name == "current" ? poseidon::type_of<Floats>() : poseidon::Type::Float;
}

// No number in it is nan or infinite.
bool finite(const Value& value) {  // NOLINT(misc-no-recursion): as deep as a setting's type
  if (const auto* list = std::get_if<poseidon::List>(&value)) {
    return std::ranges::all_of(*list, finite);
  }
  if (const auto* fields = std::get_if<poseidon::Record>(&value)) {
    return std::ranges::all_of(*fields, finite, &poseidon::Field::value);
  }
  const auto* number = std::get_if<double>(&value);
  return number == nullptr || std::isfinite(*number);
}

// Refuses a number that the setting cannot be. Depth, rates, powers and capacity are never
// negative, and only the heading may be any angle.
void check(const std::string& name, double number) {
  if (name == "yaw_rate" && (number <= 0 || number > std::numbers::pi)) {
    throw std::invalid_argument(
        "sim: setting 'yaw_rate' must be in radians/s, above 0 and at most pi");
  }
  if ((number < 0 && name != "heading") || (number > 1 && name == "battery") ||
      (number == 0 && (name == "battery_wh" || name == "max_speed"))) {
    throw std::invalid_argument("sim: setting '" + name + "' is out of range");
  }
}

poseidon::Settings merged(const poseidon::Settings& given) {
  poseidon::Settings all = defaults();
  for (const auto& [name, value] : given) {
    const auto known = all.find(name);
    if (known == all.end()) {
      throw std::invalid_argument("sim: unknown setting '" + name + "'");
    }
    auto fitted = poseidon::coerce(value, type_of_setting(name));
    if (!fitted) {  // in coerce's words, as a mission's refusal is
      throw std::invalid_argument("sim: setting '" + name + "' " + fitted.error());
    }
    const auto* list = std::get_if<poseidon::List>(&*fitted);
    if (list != nullptr && list->size() != std::get<poseidon::List>(known->second).size()) {
      throw std::invalid_argument("sim: setting '" + name + "' has the wrong length");
    }
    if (name == "geo_origin" && !marine::is_origin(from_value<GeoPosition2D>(*fitted))) {
      throw std::invalid_argument("sim: setting 'geo_origin' must be on the Earth, off the poles");
    }
    if (!finite(*fitted)) {
      throw std::invalid_argument("sim: setting '" + name + "' is out of range");
    }
    if (const auto* number = std::get_if<double>(&*fitted); number != nullptr) {
      check(name, *number);
    }
    known->second = *std::move(fitted);
  }
  if (std::get<double>(all.at("min_speed")) > std::get<double>(all.at("max_speed"))) {
    throw std::invalid_argument("sim: setting 'min_speed' is above 'max_speed'");
  }
  if (kDives && std::get<double>(all.at("depth")) > std::get<double>(all.at("max_depth"))) {
    throw std::invalid_argument("sim: setting 'depth' is more than 'max_depth'");
  }
  return all;
}

// `value` moved toward `target` by at most `step`.
double approach(double value, double target, double step) {
  return value + std::clamp(target - value, -step, step);
}

// The same heading in [0, 360).
double wrapped(double degrees) { return degrees - (360 * std::floor(degrees / 360)); }

// A kinematic vehicle: it follows the setpoints at limited rates, is carried by the current and
// drains a battery. It has no thread. Each send advances it to the tick's time, so the same
// ticks always give the same track. Only a target with a `starts` has it read the wall clock.
class Sim final : public poseidon::Io {
 public:
  Sim(poseidon::Ingest& ingest, const poseidon::Settings& settings)
      : ingest_{&ingest},
        set_{merged(settings)},
        position_{from_value<LocalPosition2D>(set_.at("start"))},
        depth_{kDives ? num("depth") : 0},
        geo_origin_{from_value<std::optional<GeoPosition2D>>(set_.at("geo_origin"))},
        heading_{wrapped(num("heading"))},
        battery_{num("battery")} {
    const double range = num("detector_range");
    if (range > 0 && !geo_origin_) {
      throw std::invalid_argument("sim: setting 'detector_range' needs 'geo_origin'");
    }
    const auto target = from_value<std::optional<sim::Target>>(set_.at("target"));
    if (target) {
      const sim::Detector detector{*target, range};  // refuses a target that cannot be
      if (range > 0) {
        detector_ = detector;
      }
    }
    ingest_->push(
        "platform.spec",
        marine::PlatformSpec{.type = kDives ? VehicleType::Underwater : VehicleType::Surface,
                             .min_speed = num("min_speed"),
                             .max_speed = num("max_speed"),
                             .yaw_rate = num("yaw_rate"),
                             .max_depth = kDives ? std::optional{num("max_depth")} : std::nullopt});
    move(0);
  }

  void send(const poseidon::Commands& commands) override {
    // What is safe while nobody commands: stop, surface if it dives, hold the heading, payload off.
    // Each command has its own, so a heading alone still turns a vehicle that can turn on the spot.
    // A setpoint that is not a number counts as not commanded.
    const auto wanted = [&commands](std::string_view key, double otherwise) {
      const double value = commands.value_or(key, otherwise);
      return std::isfinite(value) ? value : otherwise;
    };
    const double step = std::max(0.0, commands.now() - time_.value_or(commands.now()));
    time_ = commands.now();

    // The platform's own safety, whatever the tree commands: a flat battery or the operator's
    // stop halts the vehicle, brings one that dives to the surface and disengages the autopilot,
    // for good.
    engaged_ = battery_ > 0 && (num("stop_at") == 0 || commands.now() < num("stop_at"));
    const double speed = engaged_ ? wanted("autopilot.speed", 0) : 0;
    const double turn = engaged_ ? wanted("autopilot.heading", heading_) - heading_ : 0;
    payload_ = engaged_ && commands.value_or("payload.enable", false);

    speed_ = approach(speed_, std::clamp(speed, 0.0, num("max_speed")), num("acceleration") * step);
    // Rudder and fins work on the water that flows past them. The margin is for rounding.
    const bool steers = speed_ > num("min_speed") - 1e-9;
    if (steers) {  // the short way round, then back into [0, 360)
      heading_ = wrapped(approach(heading_, heading_ + std::remainder(turn, 360),
                                  num("yaw_rate") / kDegree * step));
    }
    if (kDives) {
      const double depth =
          std::clamp(engaged_ ? wanted("autopilot.depth", 0) : 0, 0.0, num("max_depth"));
      const double rise = num("rise_rate");
      if (!steers && rise > 0) {  // lighter than water, whatever depth it is told
        depth_ = approach(depth_, 0, rise * step);
      } else if (steers || depth < depth_) {  // told to, it always comes up
        depth_ = approach(depth_, depth, num("dive_rate") * step);
      }
    }
    const double watts = num("hotel_w") + (payload_ ? num("payload_w") : 0) +
                         (num("propulsion_w") * speed_ * speed_ * speed_);
    battery_ = std::max(0.0, battery_ - (watts * step / 3600 / num("battery_wh")));
    move(step);
    if (detector_ && geo_origin_) {
      const auto contact = detector_->look(commands.now(), marine::to_geo(*geo_origin_, position_));
      if (contact) {
        ingest_->push("detector.contact", *contact);
      }
    }
  }

 private:
  [[nodiscard]] double num(std::string_view setting) const {
    return std::get<double>(set_.find(setting)->second);
  }

  // Moves for `step` seconds at the present speed and heading, then reports the new state.
  void move(double step) {
    const auto current = from_value<Floats>(set_.at("current"));
    const double radians = heading_ * std::numbers::pi / 180;
    const double north = (speed_ * std::cos(radians)) + current[0];
    const double east = (speed_ * std::sin(radians)) + current[1];
    position_.north += north * step;
    position_.east += east * step;

    ingest_->push("nav.position", position_);
    if (geo_origin_) {
      const GeoPosition2D place = marine::to_geo(*geo_origin_, position_);
      ingest_->push("nav.geo_position", place);
      sim::vehicle_is_at(place);
    }
    if (kDives) {
      ingest_->push("nav.depth", depth_);
    }
    ingest_->push("nav.heading", heading_);
    ingest_->push("nav.speed", std::hypot(north, east));
    ingest_->push("nav.current", marine::Velocity2D{.north = current[0], .east = current[1]});
    ingest_->push("autopilot.engaged", engaged_);
    ingest_->push("engineering.battery", battery_);
    ingest_->push("payload.active", payload_);
    ingest_->push("comms.connected", depth_ < 1);  // a radio: only at the surface
  }

  poseidon::Ingest* ingest_;
  poseidon::Settings set_;
  LocalPosition2D position_;
  double depth_;  // always 0 on the surface vehicle
  std::optional<GeoPosition2D> geo_origin_;
  double heading_;
  double battery_;
  std::optional<sim::Detector> detector_;  // and the target it looks for
  double speed_ = 0;                       // through the water
  bool engaged_ = true;                    // following the setpoints
  bool payload_ = false;
  std::optional<double> time_;  // of the last send
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  const marine::Keys keys = (kDives ? uuv::platform() : marine::platform()) + marine::detector();
  registry.add(poseidon::IoManifest{
      .name = "sim",
      .description = kDives ? "A kinematic vehicle with an ocean current and a battery."
                            : "A kinematic surface vehicle with an ocean current and a battery.",
      .telemetry = keys.telemetry,
      .commands = keys.commands,
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
        return std::make_unique<Sim>(ingest, settings);
      }});
  sim::add_link(registry);
}
