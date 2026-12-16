#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
using poseidon::In;
using poseidon::Status;
using poseidon::TickContext;

// The ports' checks, which the Core asks before a tree runs.
std::string_view at_least_one(const poseidon::Value& value) {
  return std::get<std::int64_t>(value) >= 1 ? "" : "1 or more";
}
std::string_view not_negative(const poseidon::Value& value) {
  return std::get<double>(value) >= 0 ? "" : "zero or more";  // false for NaN
}

// Inverter, ForceSuccess and ForceFailure: replaces the child's final status.
template <Status on_success, Status on_failure>
class Final : public poseidon::Decorator {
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
class Loop : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    const Status status = ctx.tick_child(0);
    if (status == again && ++runs_ < times_(ctx)) {
      return Status::Running;
    }
    if (status != Status::Running) {
      runs_ = 0;
    }
    return status;
  }
  void stop(TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { runs_ = 0; }

 private:
  In<std::int64_t> times_{this,
                          "times",
                          again == Status::Failure ? "Runs before the failure stands."
                                                   : "Successful runs before it succeeds.",
                          {},
                          at_least_one};
  std::int64_t runs_ = 0;
};

// Fails once the child has been running for more than `seconds`. The engine stops the child.
class Timeout : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    const double started = started_.value_or(ctx.now());
    started_ = started;
    const Status status = ctx.now() - started > seconds_(ctx) ? Status::Failure : ctx.tick_child(0);
    if (status != Status::Running) {
      started_.reset();
    }
    return status;
  }
  void stop(TickContext& /*ctx*/, poseidon::StopReason /*why*/) override { started_.reset(); }

 private:
  In<double> seconds_{
      this, "seconds", "The longest the child may run, in seconds.", {}, not_negative};
  std::optional<double> started_;
};

// Ticks the child only while `condition` is true. The engine stops the child when it is not.
class Guard : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    return condition_(ctx) ? ctx.tick_child(0) : Status::Failure;
  }

 private:
  In<bool> condition_{this, "condition", "Bind to the key that allows the child to run."};
};

// Runs the child to completion once per mission, then keeps returning that result.
class OneShot : public poseidon::Decorator {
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

}  // namespace

// The standard decorators, loaded like any other plugin: they cannot reach engine internals.
POSEIDON_PLUGIN(registry) {
  using enum Status;
  registry.add<Final<Failure, Success>>("Inverter", "Swaps success and failure.");
  registry.add<Final<Success, Success>>("ForceSuccess", "Succeeds when the child ends.");
  registry.add<Final<Failure, Failure>>("ForceFailure", "Fails when the child ends.");
  registry.add<Loop<Failure>>("Retry", "Runs a failing child again, up to a number of runs.");
  registry.add<Loop<Success>>("Repeat", "Runs a succeeding child again, for a number of runs.");
  registry.add<Timeout>("Timeout", "Fails a child that runs for too long.");
  registry.add<Guard>("Guard",
                      "Ticks the child only while a condition holds, and fails otherwise.");
  registry.add<OneShot>("OneShot", "Runs the child once, then repeats its result.");
}
