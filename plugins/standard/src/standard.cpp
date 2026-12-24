#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/team.hpp"

namespace {
using poseidon::In;
using poseidon::ReadContext;
using poseidon::State;
using poseidon::Status;
using poseidon::TickContext;

std::string_view at_least_one(const poseidon::Value& value) {
  return std::get<std::int64_t>(value) >= 1 ? "" : "1 or more";
}
std::string_view not_negative(const poseidon::Value& value) {
  return std::get<double>(value) >= 0 ? "" : "zero or more";
}
std::string_view up_to_a_day(const poseidon::Value& value) {
  const auto seconds = std::get<double>(value);
  return seconds > 0 && seconds <= 86400 ? "" : "above 0, and 86400 at the most";
}
std::string_view finite(const poseidon::Value& value) {
  return std::isfinite(std::get<double>(value)) ? "" : "a finite number";
}

template <Status on_success, Status on_failure>
class Final : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    switch (ctx.tick_child()) {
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

template <Status again>
class Loop : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    const Status status = ctx.tick_child();
    if (status == again) {
      if (++*runs_ < times_(ctx)) {
        return Status::Running;
      }
      *runs_ = 0;
    }
    return status;
  }

 private:
  In<std::int64_t> times_{this, "times",
                          again == Status::Failure ? "Runs before the failure stands."
                                                   : "Successful runs before it succeeds.",
                          at_least_one};
  State<std::int64_t> runs_{this};
};

// docs: timeout
class Timeout : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    const double started = started_.value_or(ctx.now() - *ran_);
    started_ = started;
    *ran_ = ctx.now() - started;
    const bool over = *ran_ > seconds_(ctx);
    if (over) {
      *ran_ = 0;
    }
    const Status status = over ? Status::Failure : ctx.tick_child();
    if (status != Status::Running) {
      started_.reset();
    }
    return status;
  }
  void stop(ReadContext& /*ctx*/, poseidon::StopReason /*why*/) override { started_.reset(); }

 private:
  In<double> seconds_{this, "seconds", "The longest the child may run, in seconds.", not_negative};
  State<double> ran_{this};
  std::optional<double> started_;
};
// docs: end timeout

class Guard : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    return condition_(ctx) ? ctx.tick_child() : Status::Failure;
  }

 private:
  In<bool> condition_{this, "condition", "Bind to the key that allows the child to run."};
};

template <class Compare>
class NumberGuard : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    return Compare{}(value_(ctx), limit_(ctx)) ? ctx.tick_child() : Status::Failure;
  }

 private:
  In<double> value_{this, "value", "Bind to the key with the number to check."};
  In<double> limit_{this, "limit", "In the units of the value. At the limit the guard fails.",
                    finite};
};

class OneShot : public poseidon::Decorator {
 public:
  Status tick(TickContext& ctx) override {
    if (const std::optional<bool> succeeded = *succeeded_) {
      return *succeeded ? Status::Success : Status::Failure;
    }
    const Status status = ctx.tick_child();
    if (status != Status::Running) {
      *succeeded_ = status == Status::Success;
    }
    return status;
  }

 private:
  State<std::optional<bool>> succeeded_{this, std::nullopt, poseidon::Lasts::Mission};
};

class StaySilent : public poseidon::Action {
 public:
  Status on_tick(TickContext& ctx) override {
    const double started = started_.value_or(ctx.now() - *ran_);
    started_ = started;
    *ran_ = ctx.now() - started;
    if (const double until = started + at_most_(ctx); ctx.now() < until) {
      silent_until_.set(ctx, until);
    }
    return Status::Running;
  }
  void on_stop(ReadContext& /*ctx*/, poseidon::StopReason /*why*/) override { started_.reset(); }

 private:
  In<double> at_most_{this, "at_most", "The longest the robot may be silent, in seconds.",
                      up_to_a_day};
  poseidon::Out<double> silent_until_{this, "silent_until", "",
                                      poseidon::Ref{std::string{poseidon::team::kSilentUntil}}};
  State<double> ran_{this};
  std::optional<double> started_;
};

}  // namespace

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
  registry.add<NumberGuard<std::greater<>>>(
      "GuardAbove", "Ticks the child only while a number is above a limit, and fails otherwise.");
  registry.add<NumberGuard<std::less<>>>(
      "GuardBelow", "Ticks the child only while a number is below a limit, and fails otherwise.");
  registry.add<OneShot>("OneShot", "Runs the child once, then repeats its result.");
  registry.add<StaySilent>("StaySilent",
                           "Sends nothing to the team while it runs, up to a time, and only "
                           "listens. It runs until it is stopped.");
}
