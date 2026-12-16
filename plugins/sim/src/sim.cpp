#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "poseidon/platform.hpp"
#include "poseidon/registry.hpp"

namespace {
using poseidon::Value;
using poseidon::nav::Point;
using Floats = std::vector<double>;

// Every setting and its default. Anything else, or a value of another shape, is refused.
poseidon::Settings defaults() {
  return {
      {"start", Point{}},         // where the vehicle is at first
      {"heading", 0.0},           // degrees true
      {"current", Floats{0, 0}},  // ocean current [north, east], m/s
      {"max_speed", 2.0},         // m/s through the water
      {"acceleration", 0.5},      // m/s^2
      {"turn_rate", 10.0},        // degrees/s
      {"dive_rate", 0.5},         // m/s
      {"battery", 1.0},           // starting charge, 0 to 1
      {"battery_wh", 500.0},      // capacity
      {"hotel_w", 20.0},          // drawn all the time
      {"payload_w", 30.0},        // drawn while the payload is on
      {"propulsion_w", 100.0},    // drawn at 1 m/s. Grows with speed cubed, so slow is cheap
      {"stop_at", 0.0},           // seconds: when the operator stops the vehicle. 0: never
  };
}

poseidon::Settings merged(const poseidon::Settings& given) {
  poseidon::Settings all = defaults();
  for (const auto& [name, value] : given) {
    const auto known = all.find(name);
    if (known == all.end()) {
      throw std::invalid_argument("sim: unknown setting '" + name + "'");
    }
    // A setting is a number, a point or a list of numbers, as its default is.
    const auto* shape = std::get_if<poseidon::List>(&known->second);
    poseidon::Type type = poseidon::Type::Float;
    if (std::holds_alternative<poseidon::Record>(known->second)) {
      type = poseidon::type_of<Point>();
    } else if (shape != nullptr) {
      type = poseidon::type_of<Floats>();
    }
    auto fitted = poseidon::coerce(value, type);
    const auto* list = fitted ? std::get_if<poseidon::List>(&*fitted) : nullptr;
    if (!fitted || (list != nullptr && list->size() != shape->size())) {
      throw std::invalid_argument("sim: setting '" + name + "' has the wrong type or length");
    }
    const auto* point = std::get_if<poseidon::Record>(&*fitted);
    if ((list != nullptr &&
         !std::ranges::all_of(
             *list, [](const Value& each) { return std::isfinite(std::get<double>(each)); })) ||
        (point != nullptr && !std::ranges::all_of(*point, [](const poseidon::Field& each) {
           return std::isfinite(std::get<double>(each.value));
         }))) {
      throw std::invalid_argument("sim: setting '" + name + "' is out of range");
    }
    // Rates, powers and capacity are never negative, and only the heading may be any angle.
    const auto* number = std::get_if<double>(&*fitted);
    if (number != nullptr &&
        (!std::isfinite(*number) || (*number < 0 && name != "heading") ||
         (*number > 1 && name == "battery") || (*number == 0 && name == "battery_wh"))) {
      throw std::invalid_argument("sim: setting '" + name + "' is out of range");
    }
    known->second = *std::move(fitted);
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
// drains a battery. It has no clock and no thread. Each send advances it to the tick's time, so
// the same ticks always give the same track.
class Sim final : public poseidon::Io {
 public:
  Sim(poseidon::Ingest& ingest, const poseidon::Settings& settings)
      : ingest_{&ingest},
        set_{merged(settings)},
        position_{from_value<Point>(set_.at("start"))},
        heading_{wrapped(num("heading"))},
        battery_{num("battery")} {
    move(0);
  }

  void send(const poseidon::Commands& commands) override {
    // A setpoint that is missing or not a number counts as not commanded.
    const auto wanted = [&commands](std::string_view key, double otherwise) {
      const Value* value = commands.get(key);
      return value != nullptr && std::isfinite(std::get<double>(*value)) ? std::get<double>(*value)
                                                                         : otherwise;
    };
    const Value* payload = commands.get("payload.enable");
    const double step = std::max(0.0, commands.now() - time_.value_or(commands.now()));
    time_ = commands.now();

    // The platform's own safety, whatever the tree commands: a flat battery or the operator's
    // stop halts the vehicle, brings it to the surface and disengages the autopilot, for good.
    engaged_ = battery_ > 0 && (num("stop_at") == 0 || commands.now() < num("stop_at"));
    const double speed = engaged_ ? wanted("autopilot.speed", 0) : 0;
    const double turn = engaged_ ? wanted("autopilot.heading", heading_) - heading_ : 0;
    const double depth = engaged_ ? wanted("autopilot.depth", position_.depth) : 0;
    payload_ = engaged_ && payload != nullptr && std::get<bool>(*payload);

    speed_ = approach(speed_, std::clamp(speed, 0.0, num("max_speed")), num("acceleration") * step);
    // The short way round, then back into [0, 360).
    heading_ =
        wrapped(approach(heading_, heading_ + std::remainder(turn, 360), num("turn_rate") * step));
    position_.depth = approach(position_.depth, std::max(depth, 0.0), num("dive_rate") * step);
    const double watts = num("hotel_w") + (payload_ ? num("payload_w") : 0) +
                         (num("propulsion_w") * speed_ * speed_ * speed_);
    battery_ = std::max(0.0, battery_ - (watts * step / 3600 / num("battery_wh")));
    move(step);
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
    ingest_->push("nav.heading", heading_);
    ingest_->push("nav.speed", std::hypot(north, east));
    ingest_->push("autopilot.engaged", engaged_);
    ingest_->push("engineering.battery", battery_);
    ingest_->push("payload.active", payload_);
    ingest_->push("comms.connected", position_.depth < 1);  // a radio: only at the surface
  }

  poseidon::Ingest* ingest_;
  poseidon::Settings set_;
  Point position_;
  double heading_;
  double battery_;
  double speed_ = 0;     // through the water
  bool engaged_ = true;  // following the setpoints
  bool payload_ = false;
  std::optional<double> time_;  // of the last send
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add(poseidon::IoManifest{
      .name = "sim",
      .description = "A kinematic vehicle with an ocean current and a battery.",
      .telemetry = poseidon::platform_telemetry(),
      .commands = poseidon::platform_commands(),
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
        return std::make_unique<Sim>(ingest, settings);
      }});
}
