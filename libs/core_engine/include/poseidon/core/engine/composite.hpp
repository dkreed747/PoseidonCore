#pragma once

#include <cstddef>
#include <optional>

#include "poseidon/node.hpp"

namespace poseidon {

class CompositeContext : public TickContext {
 public:
  using TickContext::tick_child;
  [[nodiscard]] virtual std::size_t child_count() const = 0;
  virtual Status tick_child(std::size_t index) = 0;
  [[nodiscard]] virtual std::optional<Status> child_result(std::size_t index) const = 0;
  virtual void clear_child_results() = 0;
};

class Composite : public Node {
 public:
  static constexpr Kind kKind = Kind::Composite;
  virtual Status tick_children(CompositeContext& ctx) = 0;
  Status tick(TickContext& ctx) final {
    return tick_children(dynamic_cast<CompositeContext&>(ctx));
  }
};

}  // namespace poseidon
