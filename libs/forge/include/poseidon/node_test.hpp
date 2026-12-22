#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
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

// How GoogleTest prints a Status and a StopReason, which it would show as bytes. Every file of a
// test program that prints one includes this header, or the bytes may win.
inline void PrintTo(Status status, std::ostream* out) {
  switch (status) {
    case Status::Success:
      *out << "Success";
      break;
    case Status::Failure:
      *out << "Failure";
      break;
    case Status::Running:
      *out << "Running";
      break;
  }
}
inline void PrintTo(StopReason why, std::ostream* out) {
  switch (why) {
    case StopReason::Completed:
      *out << "Completed";
      break;
    case StopReason::Preempted:
      *out << "Preempted";
      break;
    case StopReason::MissionStopped:
      *out << "MissionStopped";
      break;
    case StopReason::Edited:
      *out << "Edited";
      break;
  }
}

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
    for (const Port& port : node_->ports()) {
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
    auto typed = coerce(std::move(value), node_->ports().at(index).type);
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
  // Throws where the Core would refuse the mission: a required port not set, or the wrong number of
  // children.
  Status tick(double seconds = 0.1) {
    check();
    advance(seconds);
    if (std::exchange(fresh_, false)) {
      for (detail::AnyState* state : node_->states()) {
        if (state->lasts() == Lasts::Run) {
          state->clear();
        }
      }
      clear_child_results();
    }
    Status status = Status::Failure;
    if (!guarded([&] { status = node_->tick(*this); })) {
      guarded([&] { node_->stop(*this, StopReason::Completed); });
    }
    running_ = status == Status::Running;
    fresh_ = !running_;
    succeeded_ = status == Status::Success;
    if (status == Status::Failure) {  // a mission that resumes runs its failed children again
      for (Child& child : children_) {
        if (child.result == Status::Failure) {
          child.result.reset();
        }
      }
    }
    return status;
  }
  // Stops the node if it is Running, as its parent does when it turns to another child, 0.1 seconds
  // after the last tick. The next tick starts a new run. But after StopReason::Edited, which is how
  // the Core stops an action to change its ports, it goes on with its State. And after a `resume`,
  // which makes this the stop of a node whose mission failed around it.
  void stop(StopReason why = StopReason::Preempted) {
    if (std::exchange(running_, false)) {
      fresh_ = why != StopReason::Edited;
      advance(0.1);
      guarded([&] { node_->stop(*this, why); });
    }
  }

  // Resumes the node's mission, as after a restart of the Core: a new T takes the old one's place,
  // with its State, and the next tick goes on from there. What came before says how it ended:
  // - Running: the Core died, so there was no on_stop.
  // - A stop, or a Failure: the mission failed, around this node or by it. Had its parent gone on
  //   without it instead, the Core would start it afresh, which is a `tick` with no resume.
  // - A Success: the next tick starts a new run, as under `repeat_on_resume`.
  // The clock is another one, and an input that has a value has it anew.
  void resume() {
    List saved;
    for (const detail::AnyState* state : node_->states()) {
      try {
        saved.push_back(state->save());
      } catch (const std::exception& error) {
        fault(std::string{"a State cannot be saved: "} + error.what());
        saved.push_back(state->initial());
      }
    }
    node_.reset();  // first, so that the new one can have what it held
    node_ = std::make_unique<T>();
    for (std::size_t index = 0; index < saved.size(); ++index) {
      node_->states().at(index)->restore(saved.at(index));
    }
    running_ = false;
    fresh_ = succeeded_;
    outputs_.clear();
    now_ = kResumed;
    tick_ = kFirstTick;
    for (Input& input : inputs_) {
      input.tick = input.stored ? tick_ + 1 : 0;
    }
  }

  // Whether the node wrote an output port in the last tick. False after a stop or a resume.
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
  [[nodiscard]] int child_ticks(std::size_t index) const {
    if (index >= children_.size()) {
      throw std::invalid_argument(
          std::format("the node has no child {}, only {} from 0", index, children_.size()));
    }
    return children_.at(index).ticks;
  }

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

  // Throws for what the Core refuses before it flies.
  void check() const {
    const std::size_t count = children_.size();
    if (T::kKind == Kind::Decorator && count != 1) {
      throw std::logic_error(
          "a decorator has one child. Say what it returns: node.children({Status::Running})");
    }
    if (T::kKind == Kind::Composite && count == 0) {
      throw std::logic_error(
          "a composite has children. Say what each returns: node.children({Status::Running})");
    }
    if ((T::kKind == Kind::Action || T::kKind == Kind::Condition) && count != 0) {
      throw std::logic_error("an action or a condition has no children");
    }
    for (std::size_t index = 0; index < inputs_.size(); ++index) {
      const Port& port = node_->ports().at(index);
      if (port.direction == Port::Direction::In && port.type.kind != Type::Optional &&
          !inputs_.at(index).stored && !inputs_.at(index).bound) {
        throw std::logic_error(
            std::format("input port '{0}' is required. Give it a value with "
                        "node.set(\"{0}\", ...), or none with node.expire(\"{0}\")",
                        port.name));
      }
    }
  }
  // To a later tick of the Core, in which the node is ticked or stopped.
  void advance(double seconds) {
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
    outputs_.clear();
    commands_.clear();
  }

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
    for (std::size_t index = 0; index < node_->ports().size(); ++index) {
      const Port& port = node_->ports().at(index);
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
      const Port& spec = node_->ports().at(port);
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
    // An output that is a key by default is a command, and a node may write it once a tick.
    if (const auto* key = std::get_if<Ref>(&node_->ports().at(port).fallback);
        key != nullptr && !commands_.insert(key->key).second) {
      throw std::runtime_error("command key '" + key->key + "' was written twice in one tick");
    }
    outputs_.insert_or_assign(port, std::move(value));
  }

  std::unique_ptr<Node> node_ = std::make_unique<T>();
  std::vector<Input> inputs_;             // one for each port, an output's unused
  std::map<std::size_t, Value> outputs_;  // of the last tick, by the port's place
  std::set<std::string> commands_;        // the keys written in it, which two ports may share
  std::vector<Child> children_;
  std::vector<std::string> faults_;
  // A mission starts long after its Core did, so a node that takes the clock to start at 0 fails.
  // After a resume the clock is behind, so one that keeps a time in a State fails too. Ticks count
  // from the same number again, so one that keeps a tick there can take a new value for an old one.
  static constexpr double kStarted = 1000;
  static constexpr double kResumed = 700;
  static constexpr std::uint64_t kFirstTick = 10000;
  double now_ = kStarted;
  std::uint64_t tick_ = kFirstTick;
  bool running_ = false;
  bool fresh_ = true;       // the next tick starts a new run
  bool succeeded_ = false;  // in the last tick
};

}  // namespace poseidon
