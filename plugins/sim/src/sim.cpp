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

constexpr double kTenDegrees = std::numbers::pi / 18;

poseidon::Settings defaults() {
  poseidon::Settings all{
      {"start", LocalPosition2D{}},
      {"geo_origin", Value{}},

      {"yaw", 0.0},
      {"current", Floats{0, 0}},
      {"max_speed", 2.0},
      {"acceleration", 0.5},
      {"min_speed", 0.0},
      {"yaw_rate", kTenDegrees},
      {"battery", 1.0},
      {"battery_wh", 500.0},
      {"hotel_w", 20.0},
      {"payload_w", 30.0},
      {"propulsion_w", 100.0},
      {"stop_at", 0.0},

      {"target", Value{}},
      {"detector_range", 0.0},
  };
  if (kDives) {
    all.emplace("depth", 0.0);
    all.emplace("max_depth", 100.0);
    all.emplace("seabed", Value{});
    all.emplace("dive_rate", 0.5);
    all.emplace("rise_rate", 0.0);
  }
  return all;
}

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

bool finite(const Value& value) {  // NOLINT(misc-no-recursion)
  if (const auto* list = std::get_if<poseidon::List>(&value)) {
    return std::ranges::all_of(*list, finite);
  }
  if (const auto* fields = std::get_if<poseidon::Record>(&value)) {
    return std::ranges::all_of(*fields, finite, &poseidon::Field::value);
  }
  const auto* number = std::get_if<double>(&value);
  return number == nullptr || std::isfinite(*number);
}

void refuse_out_of_range(const std::string& name, double number) {
  if (name == "yaw_rate" && (number <= 0 || number > std::numbers::pi)) {
    throw std::invalid_argument(
        "sim: setting 'yaw_rate' must be in radians/s, above 0 and at most pi");
  }
  if (name == "yaw" && !marine::is_yaw(number)) {
    throw std::invalid_argument("sim: setting 'yaw' must be in radians, from -2 pi to 2 pi");
  }
  if ((number < 0 && name != "yaw") || (number == 0 && name == "seabed") ||
      (number > 1 && name == "battery") ||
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
    if (!fitted) {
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
      refuse_out_of_range(name, *number);
    }
    known->second = *std::move(fitted);
  }
  if (std::get<double>(all.at("min_speed")) > std::get<double>(all.at("max_speed"))) {
    throw std::invalid_argument("sim: setting 'min_speed' is above 'max_speed'");
  }
  if (kDives && std::get<double>(all.at("depth")) > std::get<double>(all.at("max_depth"))) {
    throw std::invalid_argument("sim: setting 'depth' is more than 'max_depth'");
  }
  if (kDives && std::get<double>(all.at("rise_rate")) > 0 &&
      std::get<double>(all.at("min_speed")) == 0) {
    throw std::invalid_argument("sim: setting 'rise_rate' needs a 'min_speed' above 0");
  }
  if (kDives) {
    const auto seabed = from_value<std::optional<double>>(all.at("seabed"));
    if (seabed && std::get<double>(all.at("depth")) > *seabed) {
      throw std::invalid_argument("sim: setting 'depth' is below the 'seabed'");
    }
  }
  return all;
}

double approach(double value, double target, double step) {
  return value + std::clamp(target - value, -step, step);
}

class Sim final : public poseidon::Io {
 public:
  Sim(poseidon::Ingest& ingest, const poseidon::Settings& settings)
      : ingest_{&ingest},
        set_{merged(settings)},
        position_{from_value<LocalPosition2D>(set_.at("start"))},
        depth_{kDives ? num("depth") : 0},
        seabed_{kDives ? from_value<std::optional<double>>(set_.at("seabed")) : std::nullopt},
        geo_origin_{from_value<std::optional<GeoPosition2D>>(set_.at("geo_origin"))},
        yaw_{marine::wrapped(num("yaw"))},
        battery_{num("battery")} {
    const double range = num("detector_range");
    const auto target = from_value<std::optional<sim::Target>>(set_.at("target"));
    if (range > 0 && !target) {
      throw std::invalid_argument("sim: setting 'detector_range' needs a 'target'");
    }
    if (target && range == 0) {
      throw std::invalid_argument("sim: setting 'target' needs a 'detector_range' above 0");
    }
    if (target && !geo_origin_) {
      throw std::invalid_argument("sim: setting 'target' needs a 'geo_origin'");
    }
    if (target) {
      detector_.emplace(*target, range);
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
    const auto wanted = [&commands](std::string_view key, double otherwise) {
      const double value = commands.value_or(key, otherwise);
      return std::isfinite(value) ? value : otherwise;
    };
    const double step = std::max(0.0, commands.now() - time_.value_or(commands.now()));
    time_ = commands.now();

    engaged_ = battery_ > 0 && (num("stop_at") == 0 || commands.now() < num("stop_at"));
    const double speed = engaged_ ? wanted("autopilot.speed", 0) : 0;
    const double yaw = engaged_ ? wanted("autopilot.yaw", yaw_) : yaw_;
    payload_ = engaged_ && commands.value_or("payload.enable", false);

    speed_ = approach(speed_, std::clamp(speed, 0.0, num("max_speed")), num("acceleration") * step);
    const bool steers = speed_ > num("min_speed") - 1e-9;
    if (steers) {
      yaw_ = marine::wrapped(
          approach(yaw_, yaw_ + marine::shortest_turn(yaw_, yaw), num("yaw_rate") * step));
    }
    if (kDives) {
      const double depth =
          std::clamp(engaged_ ? wanted("autopilot.depth", 0) : 0, 0.0,
                     std::min(num("max_depth"), seabed_.value_or(num("max_depth"))));
      const double rise = num("rise_rate");
      if (!steers && rise > 0) {
        depth_ = approach(depth_, 0, rise * step);
      } else if (steers || depth < depth_) {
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

  void move(double step) {
    const auto current = from_value<Floats>(set_.at("current"));
    const double north = (speed_ * std::cos(yaw_)) + current[0];
    const double east = (speed_ * std::sin(yaw_)) + current[1];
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
      if (seabed_) {
        ingest_->push("nav.altitude", *seabed_ - depth_);
      }
    }
    ingest_->push("nav.yaw", yaw_);
    ingest_->push("nav.speed", std::hypot(north, east));
    ingest_->push("nav.current", marine::Velocity2D{.north = current[0], .east = current[1]});
    ingest_->push("autopilot.engaged", engaged_);
    ingest_->push("engineering.battery", battery_);
    ingest_->push("payload.active", payload_);
    ingest_->push("comms.connected", depth_ < 1);
  }

  poseidon::Ingest* ingest_;
  poseidon::Settings set_;
  LocalPosition2D position_;
  double depth_;
  std::optional<double> seabed_;
  std::optional<GeoPosition2D> geo_origin_;
  double yaw_;
  double battery_;
  std::optional<sim::Detector> detector_;
  double speed_ = 0;
  bool engaged_ = true;
  bool payload_ = false;
  std::optional<double> time_;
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
