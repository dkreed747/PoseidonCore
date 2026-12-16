#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/value.hpp"

namespace poseidon {

enum class Status : std::uint8_t { Success, Failure, Running };
enum class StopReason : std::uint8_t { Completed, Preempted, MissionStopped, Edited };

// Everything a node can reach: its own ports, the time, its children. The engine implements it
// over the real blackboard and a test implements it over a fake.
class TickContext {
 public:
  virtual ~TickContext() = default;

  // The value bound to an input port, or null when the bound key has never been written. Throws
  // if the key's value is not what the port's check takes, which fails the node with a fault.
  [[nodiscard]] virtual const Value* input(std::string_view port) const = 0;
  virtual void output(std::string_view port, Value value) = 0;

  // Seconds on the Core's clock. A node never reads the wall clock or assumes a tick period.
  [[nodiscard]] virtual double now() const = 0;
  // Reports a problem to clients without failing the node. To fail, throw or return Failure.
  virtual void fault(std::string_view what) = 0;

  // Children, for decorators (exactly one) and composites. A child left Running that its parent
  // does not tick again is stopped by the engine, so a node never stops a child itself.
  [[nodiscard]] virtual std::size_t child_count() const = 0;
  virtual Status tick_child(std::size_t index) = 0;

  // An input port's value as a plain C++ type. Throws if it has none, which fails the node with
  // a fault.
  template <class T>
  [[nodiscard]] T get(std::string_view port) const {
    const Value* value = input(port);
    if (value == nullptr) {
      throw std::runtime_error("input port '" + std::string{port} + "' has no value");
    }
    try {
      return from_value<T>(*value);
    } catch (const std::exception& error) {
      throw std::runtime_error("input port '" + std::string{port} + "' " + error.what());
    }
  }
};

// The one contract the engine ticks. Decorators and composites implement it directly.
class Node {
 public:
  virtual ~Node() = default;
  virtual Status tick(TickContext& ctx) = 0;
  // Called once when a node that last returned Running will not be ticked again.
  virtual void stop(TickContext& /*ctx*/, StopReason /*why*/) {}
};

// Work over time. Every on_start is followed by exactly one on_stop, with the reason.
class Action : public Node {
 public:
  virtual Status on_start(TickContext& ctx) = 0;
  virtual Status on_tick(TickContext& ctx) = 0;
  virtual void on_stop(TickContext& /*ctx*/, StopReason /*why*/) {}

  Status tick(TickContext& ctx) final {
    const bool resuming = std::exchange(running_, true);
    Status status = Status::Failure;
    try {
      status = resuming ? on_tick(ctx) : on_start(ctx);
    } catch (...) {
      stop(ctx, StopReason::Completed);  // a throw ends the action like a failure does
      throw;
    }
    if (status != Status::Running) {
      stop(ctx, StopReason::Completed);
    }
    return status;
  }
  void stop(TickContext& ctx, StopReason why) final {
    if (running_) {
      running_ = false;
      on_stop(ctx, why);
    }
  }

 private:
  bool running_ = false;
};

// An answer within the tick. Never Running.
class Condition : public Node {
 public:
  virtual bool evaluate(TickContext& ctx) = 0;
  Status tick(TickContext& ctx) final { return evaluate(ctx) ? Status::Success : Status::Failure; }
};

}  // namespace poseidon
