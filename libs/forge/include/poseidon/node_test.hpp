#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/io.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

// One node of class T, run by a test instead of a Core: no mission file, no other plugin.
//   NodeTest<AtLeast> node;
//   node.set("value", 0.8);
//   node.set("limit", 0.2);
//   EXPECT_EQ(node.tick(), Status::Success);
// It treats the node as the Core does. A port left alone has its default, and one whose default is
// a key has no value until the test sets it. A throw is a Failure with a fault. What the test
// itself gets wrong, such as a port the node has not, throws from the call that did.
// Each port stands alone here: two that a mission binds to one key do not see each other's values.
template <std::derived_from<Node> T>
class NodeTest : TickContext {
 public:
  // Throws what the Core would say if it refused the node at load.
  NodeTest() {
    Registry{}.add<T>("NodeTest", "");
    for (const Port& port : node_.ports()) {
      const auto* key = std::get_if<Ref>(&port.fallback);
      Input& input =
          inputs_.emplace_back(telemetry(key != nullptr ? key->key : port.name, port.type, "", 0));
      input.bound = key != nullptr;
      if (const auto* literal = std::get_if<Value>(&port.fallback)) {
        input.stored = std::make_unique<Stored>(coerce(*literal, port.type).value());
      }
    }
  }

  // Gives an input port a value, as a key written just before the next tick. It stays until it is
  // set again, and its age grows. Takes what a mission file could hold there too: a whole number
  // for a float, a Record with fields left out.
  void set(std::string_view port, Value value) {
    const std::size_t index = place(port, Port::Direction::In);
    auto typed = coerce(std::move(value), node_.ports().at(index).type);
    if (!typed) {
      throw std::invalid_argument(std::format("input port '{}' {}", port, typed.error()));
    }
    Input& input = inputs_.at(index);
    input.stored = std::make_unique<Stored>(*std::move(typed));
    input.bound = true;
    input.written = now_;
    input.tick = tick_ + 1;
  }
  // Takes an input port's value away, as when a sensor goes quiet and its key gets too old. A port
  // never set is then bound to a key that nobody has written.
  void expire(std::string_view port) {
    Input& input = inputs_.at(place(port, Port::Direction::In));
    input.stored.reset();
    input.bound = true;
  }

  // Ticks the node once, `seconds` after the last tick. A node that has ended starts a new run.
  Status tick(double seconds = 0.1) {
    if (T::kKind == Kind::Decorator && children_.size() != 1) {
      throw std::logic_error(
          "a decorator has one child. Say what it returns: node.children({Status::Running})");
    }
    now_ += seconds;
    ++tick_;
    for (Input& input : inputs_) {
      if (input.stored) {  // moved, so AddressSanitizer finds a node that kept a reference to it
        input.stored = std::make_unique<Stored>(input.stored->value());
      }
      if (input.tick == tick_) {
        input.written = now_;
      }
    }
    if (std::exchange(fresh_, false)) {
      for (detail::AnyState* state : node_.states()) {
        if (state->lasts() == Lasts::Run) {
          state->clear();
        }
      }
      clear_child_results();
    }
    outputs_.clear();
    Status status = Status::Failure;
    if (!guarded([&] { status = node().tick(*this); })) {
      guarded([&] { node().stop(*this, StopReason::Completed); });
    }
    running_ = status == Status::Running;
    fresh_ = !running_;
    return status;
  }
  // Stops the node if it is Running, as its parent does when it turns to another child. The next
  // tick starts a new run. But after StopReason::Edited, which is how the Core stops an action to
  // change its ports, it goes on with its State.
  void stop(StopReason why = StopReason::Preempted) {
    if (std::exchange(running_, false)) {
      fresh_ = why != StopReason::Edited;
      outputs_.clear();
      guarded([&] { node().stop(*this, why); });
    }
  }

  // Whether the node wrote an output port in the last tick, or in a stop since.
  [[nodiscard]] bool wrote(std::string_view port) const {
    return outputs_.contains(place(port, Port::Direction::Out));
  }
  // What it wrote there, as plain C++: node.get<double>("speed"). Throws if it wrote nothing.
  template <class As>
  [[nodiscard]] As get(std::string_view port) const {
    const auto written = outputs_.find(place(port, Port::Direction::Out));
    if (written == outputs_.end()) {
      throw std::logic_error(std::format("output port '{}' was not written in this tick", port));
    }
    try {
      return from_value<As>(written->second);
    } catch (const std::exception& error) {
      throw std::invalid_argument(std::format("output port '{}' {}", port, error.what()));
    }
  }
  // Every fault so far, in order: what the node reported, and what it threw.
  [[nodiscard]] const std::vector<std::string>& faults() const { return faults_; }

  // Gives a decorator its child or a composite its children, by what each returns when it is
  // ticked. Called again, it changes that, and adds or removes children at the end.
  void children(const std::vector<Status>& returns) {
    children_.resize(returns.size());
    for (std::size_t index = 0; index < returns.size(); ++index) {
      children_.at(index).returns = returns.at(index);
    }
  }
  // How often the node has ticked a child, from the first tick of the test.
  [[nodiscard]] int child_ticks(std::size_t index) const { return children_.at(index).ticks; }

 private:
  struct Input {
    // Only its name shows, in a fault. The max age is 0 as only `expire` makes a value too old.
    explicit Input(Key key) : key{std::move(key)} {}
    Key key;
    bool bound = false;  // to the key. Else `stored` is the port's literal, if it has one
    std::unique_ptr<Stored> stored;
    double written = 0;
    std::uint64_t tick = 0;
  };
  struct Child {
    Status returns = Status::Success;
    std::optional<Status> result;
    int ticks = 0;
  };

  // As the Core sees it, whatever T makes private.
  Node& node() { return node_; }
  // False when the call threw, which is a fault.
  template <class Call>
  bool guarded(const Call& call) {
    try {
      call();
      return true;
    } catch (const std::exception& error) {
      fault(error.what());
    } catch (...) {
      fault("unknown exception");
    }
    return false;
  }
  [[nodiscard]] std::size_t place(std::string_view name, Port::Direction direction) const {
    std::string others;
    for (std::size_t index = 0; index < node_.ports().size(); ++index) {
      const Port& port = node_.ports().at(index);
      if (port.direction == direction) {
        if (port.name == name) {
          return index;
        }
        others += (others.empty() ? "" : ", ") + port.name;
      }
    }
    throw std::invalid_argument(std::format("the node has no {} port '{}', only: {}",
                                            direction == Port::Direction::In ? "input" : "output",
                                            name, others.empty() ? "none" : others));
  }

  [[nodiscard]] double now() const override { return now_; }
  void fault(std::string_view what) override { faults_.emplace_back(what); }
  [[nodiscard]] std::size_t child_count() const override { return children_.size(); }
  Status tick_child(std::size_t index) override {
    Child& child = children_.at(index);
    ++child.ticks;
    child.result = child.returns == Status::Running ? std::nullopt : std::optional{child.returns};
    return child.returns;
  }
  [[nodiscard]] std::optional<Status> child_result(std::size_t index) const override {
    return children_.at(index).result;
  }
  void clear_child_results() override {
    for (Child& child : children_) {
      child.result.reset();
    }
  }
  [[nodiscard]] Reading input(std::size_t port) const override {
    const Input& input = inputs_.at(port);
    if (input.stored) {
      const Port& spec = node_.ports().at(port);
      if (const std::string_view wanted = unmet(spec, input.stored->value()); !wanted.empty()) {
        throw std::runtime_error(std::format("input port '{}' must be {}", spec.name, wanted));
      }
    }
    if (!input.bound) {
      return {.stored = input.stored.get()};
    }
    Reading reading{.stored = input.stored.get(), .key = &input.key};
    if (input.tick != 0) {
      reading.age = now_ - input.written;
      reading.tick = input.tick;
    }
    return reading;
  }
  void output(std::size_t port, Value value) override {
    // An output that is a key by default is a command, and the Core takes one write of it a tick.
    if (const auto* key = std::get_if<Ref>(&node_.ports().at(port).fallback);
        key != nullptr && outputs_.contains(port)) {
      throw std::runtime_error("command key '" + key->key + "' was written twice in one tick");
    }
    outputs_.insert_or_assign(port, std::move(value));
  }

  T node_;
  std::vector<Input> inputs_;             // one for each port, an output's unused
  std::map<std::size_t, Value> outputs_;  // of the last tick, by the port's place
  std::vector<Child> children_;
  std::vector<std::string> faults_;
  double now_ = 0;
  std::uint64_t tick_ = 0;
  bool running_ = false;
  bool fresh_ = true;  // the next tick starts a new run
};

}  // namespace poseidon
