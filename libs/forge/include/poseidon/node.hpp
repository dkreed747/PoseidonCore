#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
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

// Whether a port can be bound to a key of that type: the same type, or the port is an optional
// of it and reads nothing while the key has no value.
inline bool binds(const Port& port, const Type& key) {
  return port.type == key ||
         (port.type.kind == Type::Optional && port.direction == Port::Direction::In &&
          port.type.item.front() == key);
}
// What the port's check says of a value of the port's type: words that follow "must be", or
// nothing. The Core asks through this, so a check never sees an empty optional and one that
// throws is an answer, not a crash.
POSEIDON_FORGE_EXPORT std::string_view unmet(const Port& port, const Value& value);
// A port that the tree may leave unbound: any output, and an input of an optional type.
inline bool may_be_unbound(const Port& port) {
  return port.direction == Port::Direction::Out || port.type.kind == Type::Optional;
}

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

// Everything a node can reach: its own ports, the time, its children. The engine implements it
// over the real blackboard and a test implements it over a fake.
class TickContext {
 public:
  virtual ~TickContext() = default;

  // Seconds on the Core's clock. A node never reads the wall clock or assumes a tick period.
  [[nodiscard]] virtual double now() const = 0;
  // Reports a problem to clients without failing the node. To fail, throw or return Failure.
  virtual void fault(std::string_view what) = 0;

  // Children, for decorators (exactly one) and composites. A child left Running that its parent
  // does not tick again is stopped by the engine, so a node never stops a child itself.
  [[nodiscard]] virtual std::size_t child_count() const = 0;
  virtual Status tick_child(std::size_t index) = 0;

 private:
  template <class T>
  friend class In;
  template <class T>
  friend class Out;
  // A port by its place among the node's ports. In and Out, below, are the only callers, so a
  // node reaches only the ports it declared, each in its own direction.
  // Null when the port is unbound or its key has no value. Throws if the key's value is not what
  // the port's check takes, which fails the node with a fault. What it returns stays as it is
  // until the tick ends, also when the key is written again.
  [[nodiscard]] virtual const Stored* input(std::size_t port) const = 0;
  virtual void output(std::size_t port, Value value) = 0;
};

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
  // Called once when a node that last returned Running will not be ticked again.
  virtual void stop(TickContext& /*ctx*/, StopReason /*why*/) {}

  // The node's In and Out members, in the order they are declared. This is its manifest.
  [[nodiscard]] const std::vector<Port>& ports() const { return ports_; }

 private:
  template <class T>
  friend class In;
  template <class T>
  friend class Out;
  std::size_t declare(Port port) {
    ports_.push_back(std::move(port));
    return ports_.size() - 1;
  }
  std::vector<Port> ports_;
};

namespace detail {
template <class T>
inline constexpr bool kIsOptional = false;
template <class T>
inline constexpr bool kIsOptional<std::optional<T>> = true;

// Not copied or moved: a port is its place in one node, and a copy would be a second name for
// that place, not a second port.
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
}  // namespace detail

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
  // value. Any other T throws then, which fails the node with a fault.
  // The value is lent, not copied, and good until the tick ends, even if its key is written
  // again before that. A node that wants it in a later tick keeps a copy:
  //   const Contacts& now = contacts(ctx);  // for this tick
  //   last_ = contacts(ctx);                // a member that is a Contacts: a copy, to keep
  [[nodiscard]] const T& operator()(const TickContext& ctx) const {
    if (const Stored* stored = ctx.input(index_)) {
      try {
        return stored->as<T>();
      } catch (const std::exception& error) {
        throw std::runtime_error("input port '" + node_->ports_[index_].name + "' " + error.what());
      }
    }
    if constexpr (detail::kIsOptional<T>) {
      return detail::kNothing<T>;
    } else {
      throw std::runtime_error("input port '" + node_->ports_[index_].name + "' has no value");
    }
  }

 private:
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

  void set(TickContext& ctx, const T& value) const { ctx.output(index_, value); }

 private:
  std::size_t index_;
};

// Work over time. Every on_start is followed by exactly one on_stop, with the reason. An action
// with nothing to set up overrides on_tick alone: its first tick is like the rest.
class Action : public Node {
 public:
  static constexpr Kind kKind = Kind::Action;
  virtual Status on_start(TickContext& ctx) { return on_tick(ctx); }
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
  static constexpr Kind kKind = Kind::Condition;
  virtual bool evaluate(TickContext& ctx) = 0;
  Status tick(TickContext& ctx) final { return evaluate(ctx) ? Status::Success : Status::Failure; }
};

// Exactly one child, ticked with ctx.tick_child(0).
class Decorator : public Node {
 public:
  static constexpr Kind kKind = Kind::Decorator;
};

// Any number of children.
class Composite : public Node {
 public:
  static constexpr Kind kKind = Kind::Composite;
};

}  // namespace poseidon
