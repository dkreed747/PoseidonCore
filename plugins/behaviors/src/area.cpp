#include <cmath>
#include <string_view>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

namespace {
using marine::GeoCircle;
using marine::GeoPosition2D;
using marine::LocalCircle;
using marine::LocalPosition2D;
using poseidon::In;
using poseidon::Ref;
using poseidon::TickContext;
using poseidon::Value;

bool wide(double radius) { return std::isfinite(radius) && radius > 0; }
bool real(const LocalPosition2D& place) {
  return std::isfinite(place.north) && std::isfinite(place.east);
}
std::string_view place_in_metres(const Value& value) {
  return real(from_value<LocalPosition2D>(value)) ? "" : "a place in real numbers";
}
std::string_view place_on_earth(const Value& value) {
  return marine::is_origin(from_value<GeoPosition2D>(value))
             ? ""
             : "a place on the Earth, off the poles, in degrees";
}
std::string_view circle_in_metres(const Value& value) {
  const auto [center, radius] = from_value<LocalCircle>(value);
  if (!real(center)) {
    return "an area whose 'center' is in real numbers";
  }
  return wide(radius) ? "" : "an area whose 'radius' is a number above zero";
}
std::string_view circle_on_earth(const Value& value) {
  const auto [center, radius] = from_value<GeoCircle>(value);
  if (!marine::is_origin(center)) {
    return "an area whose 'center' has a latitude and a longitude on the Earth, off the poles";
  }
  return wide(radius) ? "" : "an area whose 'radius' is a number above zero";
}

class LocalArea {
 public:
  explicit LocalArea(poseidon::Node* node)
      : area_{node, "area", "A center, metres north and east, and a radius in metres",
              circle_in_metres},
        position_{node, "position", "Where the vehicle is, metres north and east",
                  Ref{"nav.position"}, place_in_metres} {}
  [[nodiscard]] double beyond_edge(const TickContext& ctx) const {
    const auto& [center, radius] = area_(ctx);
    const LocalPosition2D& here = position_(ctx);
    return std::hypot(here.north - center.north, here.east - center.east) - radius;
  }

 private:
  In<LocalCircle> area_;
  In<LocalPosition2D> position_;
};

class GlobalArea {
 public:
  explicit GlobalArea(poseidon::Node* node)
      : area_{node, "area", "A center, latitude and longitude in degrees, and a radius in metres",
              circle_on_earth},
        position_{node, "position", "Where the vehicle is, latitude and longitude in degrees",
                  Ref{"nav.geo_position"}, place_on_earth} {}
  [[nodiscard]] double beyond_edge(const TickContext& ctx) const {
    const auto& [center, radius] = area_(ctx);
    const LocalPosition2D way = marine::to_local(center, position_(ctx));
    return std::hypot(way.north, way.east) - radius;
  }

 private:
  In<GeoCircle> area_;
  In<GeoPosition2D> position_;
};

template <class Area>
class InsideArea : public poseidon::Condition {
 public:
  bool evaluate(TickContext& ctx) override { return area_.beyond_edge(ctx) <= 0; }

 private:
  Area area_{this};
};

template <class Area>
class OutsideArea : public poseidon::Condition {
 public:
  bool evaluate(TickContext& ctx) override { return area_.beyond_edge(ctx) >= 0; }

 private:
  Area area_{this};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<InsideArea<LocalArea>>(
      "LocalInsideArea",
      "Holds while the vehicle is inside an area, in metres. Fails if nobody reports where it is. "
      "Put it first in a Sequence with memory: false, or it is asked only once.");
  registry.add<InsideArea<GlobalArea>>(
      "GlobalInsideArea",
      "Holds while the vehicle is inside an area, in latitude and longitude. Fails if nobody "
      "reports where it is. Put it first in a Sequence with memory: false, or it is asked only "
      "once.");
  registry.add<OutsideArea<LocalArea>>(
      "LocalOutsideArea",
      "Holds while the vehicle is outside an area, in metres. Fails if nobody reports where it is, "
      "which LocalInsideArea under an Inverter would not. Put it first in a Sequence with memory: "
      "false, or it is asked only once.");
  registry.add<OutsideArea<GlobalArea>>(
      "GlobalOutsideArea",
      "Holds while the vehicle is outside an area, in latitude and longitude. Fails if nobody "
      "reports where it is, which GlobalInsideArea under an Inverter would not. Put it first in a "
      "Sequence with memory: false, or it is asked only once.");
}
