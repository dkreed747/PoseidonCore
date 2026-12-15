#include <cstddef>
#include <memory>
#include <vector>

#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

// Sequence and Fallback: ticks children in order while they return `pass`. With memory it
// resumes at the child that was running, without it every tick starts from the first child.
class Chain : public Node {
 public:
  explicit Chain(Status pass) : pass_{pass} {}

  Status tick(TickContext& ctx) override {
    if (!ctx.get<bool>("memory")) {
      next_ = 0;
    }
    for (; next_ < ctx.child_count(); ++next_) {
      if (const Status status = ctx.tick_child(next_); status != pass_) {
        if (status != Status::Running) {
          next_ = 0;
        }
        return status;
      }
    }
    next_ = 0;
    return pass_;
  }
  void stop(TickContext& /*ctx*/, StopReason /*why*/) override { next_ = 0; }

 private:
  Status pass_;
  std::size_t next_ = 0;
};

// Ticks every unfinished child each tick. Fails as soon as one fails, succeeds when all have.
class Parallel : public Node {
 public:
  Status tick(TickContext& ctx) override {
    done_.resize(ctx.child_count());
    Status result = Status::Success;
    for (std::size_t child = 0; child < done_.size() && result != Status::Failure; ++child) {
      if (!done_.at(child)) {
        const Status status = ctx.tick_child(child);
        done_.at(child) = status == Status::Success;
        result = status == Status::Success ? result : status;
      }
    }
    if (result != Status::Running) {
      done_.clear();
    }
    return result;
  }
  void stop(TickContext& /*ctx*/, StopReason /*why*/) override { done_.clear(); }

 private:
  std::vector<bool> done_;
};

NodeManifest chain(std::string name, std::string description, Status pass) {
  return {.name = std::move(name),
          .kind = Kind::Composite,
          .description = std::move(description),
          .ports = {in("memory", Type::Bool,
                       "Resume at the running child instead of re-checking from the first.", true)},
          .make = [pass] { return std::make_unique<Chain>(pass); }};
}

}  // namespace

void add_composites(Registry& registry) {
  registry.add(chain("Sequence", "Ticks children in order until one fails.", Status::Success));
  registry.add(chain("Fallback", "Ticks children in order until one succeeds.", Status::Failure));
  registry.add({.name = "Parallel",
                .kind = Kind::Composite,
                .description = "Ticks all children. Fails when one fails, succeeds when all have.",
                .ports = {},
                .make = make<Parallel>});
}

}  // namespace poseidon
