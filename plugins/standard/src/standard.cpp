#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
using poseidon::Status;
using poseidon::TickContext;
using poseidon::Type;

// Inverter, ForceSuccess and ForceFailure: replaces the child's final status.
template <Status on_success, Status on_failure>
class Final : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    switch (ctx.tick_child(0)) {
      case Status::Success:
        return on_success;
      case Status::Failure:
        return on_failure;
      case Status::Running:
        break;
    }
    return Status::Running;
  }
};

// Retry and Repeat: runs the child again, one tick later, each time it returns `again`, until
// it has run `times` times.
template <Status again>
class Loop : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    const Status status = ctx.tick_child(0);
    if (status == again && ++runs_ < ctx.get<std::int64_t>("times")) {
      return Status::Running;
    }
    if (status != Status::Running) {
      runs_ = 0;
    }
    return status;
  }
  void stop(TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { runs_ = 0; }

 private:
  std::int64_t runs_ = 0;
};

// Fails once the child has been running for more than `seconds`. The engine stops the child.
class Timeout : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    const double started = started_.value_or(ctx.now());
    started_ = started;
    const Status status =
        ctx.now() - started > ctx.get<double>("seconds") ? Status::Failure : ctx.tick_child(0);
    if (status != Status::Running) {
      started_.reset();
    }
    return status;
  }
  void stop(TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { started_.reset(); }

 private:
  std::optional<double> started_;
};

// Ticks the child only while `condition` is true. The engine stops the child when it is not.
class Guard : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    return ctx.get<bool>("condition") ? ctx.tick_child(0) : Status::Failure;
  }
};

// Runs the child to completion once per mission, then keeps returning that result.
class OneShot : public poseidon::Node {
 public:
  Status tick(TickContext& ctx) override {
    if (!result_) {
      const Status status = ctx.tick_child(0);
      if (status == Status::Running) {
        return status;
      }
      result_ = status;
    }
    return *result_;
  }

 private:
  std::optional<Status> result_;
};

// The ports' checks, which the Core asks before a tree runs.
std::string_view at_least_one(const poseidon::Value& value) {
  return std::get<std::int64_t>(value) >= 1 ? "" : "1 or more";
}
std::string_view not_negative(const poseidon::Value& value) {
  return std::get<double>(value) >= 0 ? "" : "zero or more";  // false for NaN
}

using Factory = std::unique_ptr<poseidon::Node> (*)();

poseidon::NodeManifest decorator(Factory factory, std::string name, std::string description,
                                 std::vector<poseidon::Port> ports = {}) {
  return {.name = std::move(name),
          .kind = poseidon::Kind::Decorator,
          .description = std::move(description),
          .ports = std::move(ports),
          .make = factory};
}
}  // namespace

// The standard decorators, loaded like any other plugin: they cannot reach engine internals.
POSEIDON_PLUGIN(registry) {
  using enum Status;
  using poseidon::make;
  registry.add(decorator(make<Final<Failure, Success>>, "Inverter", "Swaps success and failure."));
  registry.add(
      decorator(make<Final<Success, Success>>, "ForceSuccess", "Succeeds when the child ends."));
  registry.add(
      decorator(make<Final<Failure, Failure>>, "ForceFailure", "Fails when the child ends."));
  registry.add(decorator(
      make<Loop<Failure>>, "Retry", "Runs a failing child again, up to a number of runs.",
      {poseidon::in("times", Type::Int, "Runs before the failure stands.", {}, at_least_one)}));
  registry.add(decorator(
      make<Loop<Success>>, "Repeat", "Runs a succeeding child again, for a number of runs.",
      {poseidon::in("times", Type::Int, "Successful runs before it succeeds.", {}, at_least_one)}));
  registry.add(
      decorator(make<Timeout>, "Timeout", "Fails a child that runs for too long.",
                {poseidon::in("seconds", Type::Float, "The longest the child may run, in seconds.",
                              {}, not_negative)}));
  registry.add(decorator(
      make<Guard>, "Guard", "Ticks the child only while a condition holds, and fails otherwise.",
      {poseidon::in("condition", Type::Bool, "Bind to the key that allows the child to run.")}));
  registry.add(
      decorator(make<OneShot>, "OneShot", "Runs the child once, then repeats its result."));
}
