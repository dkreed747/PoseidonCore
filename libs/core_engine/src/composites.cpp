#include <cstddef>
#include <memory>
#include <vector>

#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

// Sequence and Fallback: ticks children in order while they return `pass`. With memory it
// resumes at the child that was running, without it every tick starts from the first child.
template <Status pass>
class Chain : public Composite {
 public:
  Status tick(TickContext& ctx) override {
    if (!memory_(ctx)) {
      next_ = 0;
    }
    for (; next_ < ctx.child_count(); ++next_) {
      if (const Status status = ctx.tick_child(next_); status != pass) {
        if (status != Status::Running) {
          next_ = 0;
        }
        return status;
      }
    }
    next_ = 0;
    return pass;
  }
  void stop(TickContext& /*ctx*/, StopReason /*why*/) override { next_ = 0; }

 private:
  In<bool> memory_{this, "memory",
                   "Resume at the running child instead of re-checking from the first.", true};
  std::size_t next_ = 0;
};

// Ticks every unfinished child each tick. Fails as soon as one fails, succeeds when all have.
class Parallel : public Composite {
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

}  // namespace

void add_composites(Registry& registry) {
  registry.add<Chain<Status::Success>>("Sequence", "Ticks children in order until one fails.");
  registry.add<Chain<Status::Failure>>("Fallback", "Ticks children in order until one succeeds.");
  registry.add<Parallel>("Parallel",
                         "Ticks all children. Fails when one fails, succeeds when all have.");
}

}  // namespace poseidon
