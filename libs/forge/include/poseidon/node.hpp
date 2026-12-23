#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/export.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

struct Key;  // io.hpp

enum class Status : std::uint8_t { Success, Failure, Running };
enum class StopReason : std::uint8_t { Completed, Preempted, MissionStopped, Edited };
// Kind fixes the number of children: none, none, exactly one, any.
enum class Kind : std::uint8_t { Action, Condition, Decorator, Composite };

// A reference to a blackboard key, written `$name` in YAML.
struct Ref {
  std::string key;
  bool operator==(const Ref&) const = default;
};
// What a port is bound to. Unbound is only legal as a default: it makes an input port required,
// unless its type is an optional, and an output port discarded.
struct Unbound {
  bool operator==(const Unbound&) const = default;
};
using Binding = std::variant<Unbound, Value, Ref>;

// What a port's value must be, in words that follow "must be", or nothing when the value is
// that. The value is of the port's type and never nothing: an empty optional is not asked.
//   std::string_view above_zero(const Value& value) {
//     return std::get<double>(value) > 0 ? "" : "above zero";
//   }
// It may be asked on another thread while nodes tick, so it must share nothing with them.
using Check = std::string_view (*)(const Value&);

// A port as the catalog, the compiler and a subtree's interface see it. A node declares its own
// as In and Out members, below.
struct Port {
  enum class Direction : std::uint8_t { In, Out };
  std::string name;
  Direction direction;
  Type type;
  std::string description;  // meaning and units
  // Used when the tree does not bind the port. A Ref to a world-scope key is how a node
  // declares the telemetry and commands it requires.
  Binding fallback;
  // Asked by the Core of a literal when a tree is compiled or edited, and of a key's value when
  // the node reads it. So a tree with a bad literal never runs, and a node never sees a bad value.
  Check check = nullptr;
  bool operator==(const Port&) const = default;
};

// A port for a subtree's interface or a test. A node's own ports are its In and Out members.
inline Port in(std::string name, Type type, std::string description, Binding fallback = {},
               Check check = nullptr) {
  return {.name = std::move(name),
          .direction = Port::Direction::In,
          .type = std::move(type),
          .description = std::move(description),
          .fallback = std::move(fallback),
          .check = check};
}
inline Port out(std::string name, Type type, std::string description, Binding fallback = {}) {
  return {.name = std::move(name),
          .direction = Port::Direction::Out,
          .type = std::move(type),
          .description = std::move(description),
          .fallback = std::move(fallback),
          .check = nullptr};
}

// What the port's check says of a value of the port's type: words that follow "must be", or
// nothing. The Core asks through this, so a check never sees an empty optional and one that
// throws is an answer, not a crash.
POSEIDON_FORGE_EXPORT std::string_view unmet(const Port& port, const Value& value);

namespace detail {
// What tells one plugin's conversions from another's: an address inside its own library. Hidden,
// or two libraries could share it, and one type may be laid out differently in each.
template <class T>
[[gnu::visibility("hidden")]] inline char tag = 0;  // NOLINT(*-avoid-non-const-global-variables)
// What an optional port with no value lends. Hidden for the same reason.
template <class T>
[[gnu::visibility("hidden")]] constinit inline const T kNothing{};
}  // namespace detail

// A value as it was written or bound, which never changes, and the plain C++ values made from it.
// Each plugin that reads it converts it once, however many nodes and reads there are. Only the
// tick thread reads it.
class Stored {
 public:
  explicit Stored(Value value) : value_{std::move(value)} {}
  [[nodiscard]] const Value& value() const { return value_; }

  // The plain C++ value, which lives as long as this does. Throws what from_value throws.
  template <class T>
  [[nodiscard]] const T& as() const {
    if constexpr (detail::Shape<T>) {  // held as it is
      if (const T* held = std::get_if<T>(&value_)) {
        return *held;
      }
    }
    for (const auto& [tag, plain] : plain_) {
      if (tag == &detail::tag<T>) {
        return *static_cast<const T*>(plain.get());
      }
    }
    auto made = std::make_shared<const T>(from_value<T>(value_));
    plain_.emplace_back(&detail::tag<T>, made);
    return *made;
  }
  bool operator==(const Stored& other) const { return value_ == other.value_; }

 private:
  Value value_;
  mutable std::vector<std::pair<const void*, std::shared_ptr<const void>>> plain_;
};

// What a port holds now, as the Core or a test's fake tells it. A node sees it as a value or as a
// Sample.
struct Reading {
  const Stored* stored = nullptr;  // null: unbound, never written, or too old
  // Of the last write to the key, also when that value is now too old. These stay as they are for a
  // key never written, for a command after its tree has ended, and for a literal.
  double age = std::numeric_limits<double>::infinity();
  std::uint64_t tick = 0;
  const Key* key = nullptr;  // null: the port is unbound or a literal
};

namespace detail {
// Why a port that needs a value has none, with the key it is bound to and how old that is.
POSEIDON_FORGE_EXPORT std::string no_value(const Port& port, const Reading& reading);
}  // namespace detail

// Thrown by a port that needs a value and has none. The node fails, with a fault. If the key is
// another robot's, the node fails without one, since being out of reach is normal: a Fallback above
// it goes on with its next child. Only a mission that fails in that same tick says what was
// missing.
class POSEIDON_FORGE_EXPORT NoValue final : public std::runtime_error {
 public:
  NoValue(const Port& port, const Reading& reading)
      : std::runtime_error{detail::no_value(port, reading)}, key_{reading.key} {}
  [[nodiscard]] const Key* key() const { return key_; }

 private:
  const Key* key_;
};

// What a node can reach at any time, also while it is stopped: its input ports and the time. A
// helper that only reads takes this one, so that on_stop can call it too.
class ReadContext {
 public:
  virtual ~ReadContext() = default;

  // Seconds on the Core's clock. A node never reads the wall clock or assumes a tick period.
  [[nodiscard]] virtual double now() const = 0;
  // Reports a problem to clients without failing the node. To fail, throw or return Failure.
  virtual void fault(std::string_view what) = 0;

 private:
  template <class T>
  friend class In;
  // A port by its place among the node's ports. In and Out, below, are the only callers of this and
  // of output, so a node reaches only the ports it declared, each in its own direction.
  // Throws if the key's value is not what the port's check takes, which fails the node with a
  // fault. The value it lends stays as it is until the tick ends, also when the key is written
  // again.
  [[nodiscard]] virtual Reading input(std::size_t port) const = 0;
};

// Everything a node can reach in its tick: its own ports, the time, its children. The engine
// implements it over the real blackboard and a test implements it over a fake.
class TickContext : public ReadContext {
 public:
  // Children, for decorators (exactly one) and composites. A child left Running that its parent
  // does not tick again is stopped by the engine, so a node never stops a child itself.
  [[nodiscard]] virtual std::size_t child_count() const = 0;
  virtual Status tick_child(std::size_t index) = 0;
  // How the child ended in this run of the node, Success or Failure. Nothing while it runs, or
  // if it has not run. The
  // Core keeps it when a live edit adds or removes children, and when a mission resumes, so a
  // composite asks here which child is next instead of counting.
  [[nodiscard]] virtual std::optional<Status> child_result(std::size_t index) const = 0;
  // Takes every child_result back, so that children that have ended run again. One that was
  // interrupted keeps its State.
  virtual void clear_child_results() = 0;

 private:
  template <class T>
  friend class Out;
  virtual void output(std::size_t port, Value value) = 0;
};

// How long a State holds: for one run of its node, from its first tick until it ends or is stopped,
// or for the whole mission, however often the node runs.
enum class Lasts : std::uint8_t { Run, Mission };

namespace detail {
// Not copied or moved: a port or a State is its place in one node, and a copy would be a second
// name for that place, not a second member.
class Fixed {
 public:
  Fixed(const Fixed&) = delete;
  Fixed& operator=(const Fixed&) = delete;
  Fixed(Fixed&&) = delete;
  Fixed& operator=(Fixed&&) = delete;

 protected:
  Fixed() = default;
  ~Fixed() = default;
};

// A State of any type, as the Core clears, saves and restores it.
class AnyState : Fixed {
 public:
  [[nodiscard]] Lasts lasts() const { return lasts_; }
  virtual void clear() = 0;
  [[nodiscard]] virtual Value save() const = 0;  // throws on what no value can hold
  [[nodiscard]] virtual Value initial() const = 0;
  virtual void restore(const Value& saved) = 0;  // throws on a value of another type

 protected:
  explicit AnyState(Lasts lasts) : lasts_{lasts} {}
  ~AnyState() = default;

 private:
  Lasts lasts_;
};
}  // namespace detail

// The one contract the engine ticks. A node class derives from Action, Condition, Decorator or
// Composite, which says how many children it takes.
class Node {
 public:
  Node() = default;
  Node(const Node&) = delete;  // its ports know where they are
  Node& operator=(const Node&) = delete;
  Node(Node&&) = delete;
  Node& operator=(Node&&) = delete;
  virtual ~Node() = default;
  virtual Status tick(TickContext& ctx) = 0;
  // Called once when a node that last returned Running will not be ticked again, and when tick
  // threw. It reads ports and writes none: to stop the platform, a node stops writing.
  virtual void stop(ReadContext& /*ctx*/, StopReason /*why*/) {}

  // The node's In and Out members, in the order they are declared. This is its manifest.
  [[nodiscard]] const std::vector<Port>& ports() const { return ports_; }
  // The node's State members, in the order they are declared. For the Core and for tests.
  [[nodiscard]] const std::vector<detail::AnyState*>& states() const { return states_; }

 private:
  template <class T>
  friend class In;
  template <class T>
  friend class Out;
  template <class T>
  friend class State;
  std::size_t declare(Port port) {
    ports_.push_back(std::move(port));
    return ports_.size() - 1;
  }
  std::vector<Port> ports_;
  std::vector<detail::AnyState*> states_;
};

namespace detail {
template <class T>
inline constexpr bool kIsOptional = false;
template <class T>
inline constexpr bool kIsOptional<std::optional<T>> = true;
template <class T>
struct ItemOf {
  using type = T;
};
template <class T>
struct ItemOf<std::optional<T>> {
  using type = T;
};
}  // namespace detail

// A port's value with how fresh it is, from `In<T>::sample`. For an In<std::optional<U>>, `value`
// points to the U.
template <class T>
struct Sample {
  // Null when there is none. Good until the tick ends, like any read.
  const typename detail::ItemOf<T>::type* value = nullptr;
  // Seconds since the last write, on the Core's clock. A value past its key's max age is null and
  // still has its age, so test `value` first: `value != nullptr && age < 2`. Infinity when nobody
  // wrote it. A literal's is 0.
  double age = std::numeric_limits<double>::infinity();
  // The number of the tick of the last write, from 1. 0 when nobody wrote it. A literal's is 1.
  std::uint64_t tick = 0;
  // The port is bound, to a key or a literal.
  bool bound = false;
};

// An input port, as a member of its node:
//   In<Waypoint> target{this, "target", "Where to go"};                  // required
//   In<double> speed{this, "speed", "m/s", 1.0};                         // a default, which is a T
//   In<Point> position{this, "position", "", Ref{"example.position"}};   // a world key by default
//   In<std::optional<double>> limit{this, "limit", "m/s, if there is one"};  // may be left unbound
// and read in a tick as `target(ctx)`. Each form takes a Check as one more argument:
//   In<double> radius{this, "radius", "metres", above_zero};
template <class T>
class In : detail::Fixed {
 public:
  In(Node* node, const std::string& name, const std::string& description, Check check = nullptr)
      : In{node, in(name, type_of<T>(), description, {}, check)} {}
  // A default is a T, as a braced T would take it: no number cut short, no pointer for a bool.
  // A whole number is also a float's default, as in `double speed{1};`.
  template <class Default>
    requires requires(const Default& fallback) { T{fallback}; } ||
             (std::floating_point<T> && std::integral<Default> && !std::same_as<Default, bool>)
  In(Node* node, const std::string& name, const std::string& description, const Default& fallback,
     Check check = nullptr)
      : In{node, in(name, type_of<T>(), description, Value{T(fallback)}, check)} {}
  template <std::same_as<Ref> Key>  // so that `{}` is not read as a key with no name
  In(Node* node, const std::string& name, const std::string& description, const Key& key,
     Check check = nullptr)
      : In{node, in(name, type_of<T>(), description, key, check)} {}

  // The value now. Nothing, when T is an optional and the port is unbound or its key has no
  // value. Any other T throws NoValue then, which fails the node, with a fault unless the key is
  // another robot's.
  // The value is lent, not copied, and good until the tick ends, even if its key is written
  // again before that. A node that wants it in a later tick keeps a copy. A pointer, a std::span or
  // a std::string_view into it is no copy.
  //   const Contacts& now = contacts(ctx);  // for this tick
  //   *last_ = contacts(ctx);               // a State<Contacts>: a copy, to keep
  [[nodiscard]] const T& operator()(const ReadContext& ctx) const {
    const Reading now = ctx.input(index_);
    if (now.stored != nullptr) {
      return plain(*now.stored);
    }
    if constexpr (detail::kIsOptional<T>) {
      return detail::kNothing<T>;
    } else {
      throw NoValue{node_->ports_[index_], now};
    }
  }

  // The value now with how fresh it is. No value is an answer here, so it does not throw for any
  // T. A value that the port's check refuses still does. To act on each new value once, keep the
  // tick of the last one in a plain member that on_start sets to 0. Each run then takes the value
  // it finds on the key once. Not in a State: ticks count from 1 again after a restart.
  // Only an action has on_start, which also runs when a live edit changes its ports. In any other
  // node the first look after such an edit may take a new value for the last one.
  //   const auto fix = fix_.sample(ctx);
  //   if (fix.value != nullptr && fix.tick != last_) {
  //     last_ = fix.tick;
  //     filter_.add(*fix.value);
  //   }
  [[nodiscard]] Sample<T> sample(const ReadContext& ctx) const {
    const Reading now = ctx.input(index_);
    Sample<T> sample{
        .value = nullptr, .age = now.age, .tick = now.tick, .bound = now.key != nullptr};
    if (now.stored != nullptr) {
      if (now.key == nullptr) {  // a literal: always fresh, and new once
        sample.age = 0;
        sample.tick = 1;
        sample.bound = true;
      }
      const T& value = plain(*now.stored);
      if constexpr (detail::kIsOptional<T>) {
        sample.value = value ? &*value : nullptr;
      } else {
        sample.value = &value;
      }
    }
    return sample;
  }

 private:
  [[nodiscard]] const T& plain(const Stored& stored) const {
    try {
      return stored.as<T>();
    } catch (const std::exception& error) {
      throw std::runtime_error("input port '" + node_->ports_[index_].name + "' " + error.what());
    }
  }
  In(Node* node, Port port) : node_{node}, index_{node->declare(std::move(port))} {}
  const Node* node_;
  std::size_t index_;
};

// An output port, written in a tick as `range.set(ctx, 12.5)`. Unbound, the value is discarded.
//   Out<double> range{this, "range", "metres"};
//   Out<double> speed{this, "speed", "m/s", Ref{"example.speed"}};       // a world key by default
template <class T>
class Out : detail::Fixed {
 public:
  Out(Node* node, const std::string& name, const std::string& description)
      : index_{node->declare(out(name, type_of<T>(), description))} {}
  template <std::same_as<Ref> Key>
  Out(Node* node, const std::string& name, const std::string& description, const Key& key)
      : index_{node->declare(out(name, type_of<T>(), description, key))} {}

  // Not in on_stop, whose ReadContext does not fit here: stop writing, and the Io makes it safe.
  void set(TickContext& ctx, const T& value) const { ctx.output(index_, value); }

 private:
  std::size_t index_;
};

// What a node has done so far, as a member beside its ports, of any type a port can have. It is
// used like a pointer to its value. A survey that goes on at its line when the mission resumes:
//   class Survey : public poseidon::Action {
//    public:
//     Status on_start(TickContext& ctx) override {
//       sonar_.open();  // a plain member is made anew, so it is set here. line_ is not
//       return on_tick(ctx);
//     }
//     Status on_tick(TickContext& ctx) override {
//       if (sonar_.flown(*line_)) {
//         ++*line_;
//       }
//       return *line_ >= lines_(ctx) ? Status::Success : Status::Running;
//     }
//    private:
//     In<int> lines_{this, "lines", "How many to fly"};
//     State<int> line_{this};  // from 0. `line_{this, 1}` is from 1
//     Sonar sonar_;
//   };
//
// The Core owns it. Each run of the node finds it as declared, or each mission with
// `State<bool> dropped_{this, false, Lasts::Mission}`. It outlives a live edit of the node's ports
// and is saved with the mission: one that failed or was interrupted resumes with a new node object,
// whose on_start finds the State as it was left. So keep here what must not be done twice, and:
// - Do not set it in on_start. That works until a mission resumes, and then loses the progress.
// - If it is why you return Failure, set it back first, as in `*misses_ = 0`. Or the mission fails
//   again at once each time it resumes.
// - After a live edit it meets ports with other values: a line may be past the last one.
// - Never keep ctx.now() here. The clock is another one after a restart: keep a length of time.
template <class T>
class State final : public detail::AnyState {
 public:
  explicit State(Node* node, T initial = T{}, Lasts lasts = Lasts::Run)
      : AnyState{lasts}, value_{initial}, initial_{std::move(initial)} {
    static_assert(Plain<T>, POSEIDON_NOT_PLAIN);
    try {
      static_cast<void>(
          Value{value_});  // refused with the plugin, not found out when a mission fails
    } catch (const std::exception& error) {
      throw std::invalid_argument(std::string{"a State's initial value "} + error.what());
    }
    node->states_.push_back(this);
  }
  T& operator*() { return value_; }
  const T& operator*() const { return value_; }
  T* operator->() { return &value_; }
  const T* operator->() const { return &value_; }

 private:
  void clear() override { value_ = initial_; }
  [[nodiscard]] Value save() const override { return Value{value_}; }
  [[nodiscard]] Value initial() const override { return Value{initial_}; }
  void restore(const Value& saved) override { value_ = from_value<T>(saved); }

  T value_;
  T initial_;
};

// Work over time. Every on_start is followed by exactly one on_stop, with the reason. An action
// with nothing to set up overrides on_tick alone: its first tick is like the rest.
// on_stop puts back what is the action's own, such as a device it opened. It cannot write a port.
// To stop the vehicle it does nothing: a command that is no longer written is released, and the Io
// makes it safe.
class Action : public Node {
 public:
  static constexpr Kind kKind = Kind::Action;
  virtual Status on_start(TickContext& ctx) { return on_tick(ctx); }
  virtual Status on_tick(TickContext& ctx) = 0;
  virtual void on_stop(ReadContext& /*ctx*/, StopReason /*why*/) {}

  Status tick(TickContext& ctx) final {
    const bool resuming = std::exchange(running_, true);
    // A throw goes to the engine, which reports it and then calls stop.
    const Status status = resuming ? on_tick(ctx) : on_start(ctx);
    if (status != Status::Running) {
      stop(ctx, StopReason::Completed);
    }
    return status;
  }
  void stop(ReadContext& ctx, StopReason why) final {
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
  static constexpr Kind kKind = Kind::Condition;
  virtual bool evaluate(TickContext& ctx) = 0;
  Status tick(TickContext& ctx) final { return evaluate(ctx) ? Status::Success : Status::Failure; }
};

// Exactly one child, ticked with ctx.tick_child(0). A live edit changes the ports of a decorator or
// a composite while it runs, so it reads them in each tick.
class Decorator : public Node {
 public:
  static constexpr Kind kKind = Kind::Decorator;
};

// Any number of children. A live edit adds and removes them while it runs, so it keeps no child's
// index and no count from one tick to the next: ctx.child_result says where it was.
class Composite : public Node {
 public:
  static constexpr Kind kKind = Kind::Composite;
};

}  // namespace poseidon
