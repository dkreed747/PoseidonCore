#include <cmath>
#include <format>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

namespace {
using marine::Contact;
using marine::GeoPosition2D;
using marine::LocalPosition2D;
using poseidon::In;
using poseidon::Out;
using poseidon::Ref;
using poseidon::State;
using poseidon::Status;
using poseidon::TickContext;

std::string_view above_zero(const poseidon::Value& value) {
  const double number = std::get<double>(value);
  return std::isfinite(number) && number > 0 ? "" : "a number above zero";
}
std::string_view on_earth(const poseidon::Value& value) {
  return marine::is_origin(from_value<GeoPosition2D>(value))
             ? ""
             : "a place on the Earth, off the poles, in degrees";
}
std::string_view trackable(const poseidon::Value& value) {
  const auto contact = from_value<Contact>(value);
  if (!marine::is_origin(contact.position)) {
    return "a contact whose 'position' is on the Earth, off the poles";
  }
  if (!marine::is_yaw(contact.course.value_or(0))) {
    return "a contact whose 'course' is in radians, from -2 pi to 2 pi";
  }
  return std::isfinite(contact.speed.value_or(0)) ? "" : "a contact whose 'speed' is a real number";
}

GeoPosition2D place_after(const Contact& contact, double seconds) {
  const double way = contact.speed.value_or(0) * seconds;
  const double course = contact.course.value_or(0);
  return marine::to_geo(contact.position,
                        {.north = way * std::cos(course), .east = way * std::sin(course)});
}

class ContactReported : public poseidon::Condition {
 public:
  bool evaluate(TickContext& ctx) override { return contact_(ctx).has_value(); }

 private:
  In<std::optional<Contact>> contact_{this, "contact", "The key that contacts are reported on",
                                      Ref{"detector.contact"}, trackable};
};

class TagContact : public poseidon::Action {
 public:
  Status on_start(TickContext& ctx) override {
    looked_ = ctx.now();
    heard_ = false;
    near_since_.reset();
    return on_tick(ctx);
  }
  Status on_tick(TickContext& ctx) override {
    const Contact& contact = latest(ctx);
    const GeoPosition2D there = place_after(contact, *age_);
    place_.set(ctx, there);

    const LocalPosition2D way = marine::to_local(position_(ctx), there);
    if (!heard_ || std::hypot(way.north, way.east) > distance_(ctx)) {
      near_since_.reset();
      return Status::Running;
    }
    near_since_ = near_since_.value_or(ctx.now());
    if (ctx.now() - *near_since_ < seconds_(ctx)) {
      return Status::Running;
    }
    tagged_.set(
        ctx,
        {.id = contact.id, .position = there, .course = contact.course, .speed = contact.speed});
    return Status::Success;
  }

 private:
  const Contact& latest(TickContext& ctx) {
    const auto report = contact_.sample(ctx);
    *age_ += ctx.now() - looked_;
    looked_ = ctx.now();
    if (report.value != nullptr) {
      *last_ = *report.value;
      *age_ = report.age;
      heard_ = true;
    }
    const std::optional<Contact>& last = *last_;
    if (!last) {
      throw std::runtime_error("there is no contact to go after: nobody reports one");
    }
    if (const double oldest = oldest_(ctx); *age_ > oldest) {
      throw std::runtime_error(
          std::format("the contact is lost: its last report is more than {} s old", oldest));
    }
    return *last;
  }

  In<std::optional<Contact>> contact_{this, "contact", "The key that contacts are reported on",
                                      Ref{"detector.contact"}, trackable};
  In<double> distance_{this, "distance", "How near counts, metres over the ground", 10.0,
                       above_zero};
  In<double> seconds_{this, "seconds", "How long it must stay that near", 3.0, above_zero};
  In<double> oldest_{this, "oldest", "The oldest report it goes by, seconds", 60.0, above_zero};
  In<GeoPosition2D> position_{this, "position",
                              "Where the vehicle is, latitude and longitude in degrees",
                              Ref{"nav.geo_position"}, on_earth};
  Out<GeoPosition2D> place_{this, "place",
                            "Where the contact is now, by its last report: where to drive"};
  Out<Contact> tagged_{this, "tagged",
                       "The contact once it is tagged, with its position moved on to now"};
  State<std::optional<Contact>> last_{this};
  State<double> age_{this};
  double looked_ = 0;
  bool heard_ = false;
  std::optional<double> near_since_;
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<ContactReported>(
      "ContactReported",
      "Holds while somebody reports a contact. To wait for one, put it in a Retry.");
  registry.add<TagContact>(
      "TagContact",
      "Works out where a contact is now from its last report, and succeeds once the vehicle has "
      "been near it for some time. Fails when the last report is too old. It does not drive: put "
      "it in a Parallel with successes: 1 and failures: 1, before a behavior that goes to its "
      "`place`.");
}
