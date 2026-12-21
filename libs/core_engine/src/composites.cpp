#include <cstddef>
#include <utility>

#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

// Sequence and Fallback: ticks children in order while they return `pass`. With memory it goes past
// those that have, without it every tick starts from the first child.
template <Status pass>
class Chain : public Composite {
 public:
  Status tick(TickContext& ctx) override {
    // Only the first tick of a mission that resumes finds children that have ended before it.
    if (!std::exchange(ticked_, true) && repeat_on_resume_(ctx)) {
      ctx.clear_child_results();
    }
    const bool memory = memory_(ctx);
    for (std::size_t child = 0; child < ctx.child_count(); ++child) {
      if (memory && ctx.child_result(child) == pass) {
        continue;
      }
      if (const Status status = ctx.tick_child(child); status != pass) {
        return status;
      }
    }
    return pass;
  }

 private:
  In<bool> memory_{this, "memory",
                   "Go on at the running child instead of re-checking from the first.", true};
  In<bool> repeat_on_resume_{this, "repeat_on_resume",
                             "When a failed or interrupted mission resumes, run the finished "
                             "children again, then go on with the one that was interrupted.",
                             false};
  bool ticked_ = false;
};

// Ticks every unfinished child each tick. Fails as soon as one fails, succeeds when all have.
class Parallel : public Composite {
 public:
  Status tick(TickContext& ctx) override {
    Status result = Status::Success;
    for (std::size_t child = 0; child < ctx.child_count() && result != Status::Failure; ++child) {
      if (ctx.child_result(child) != Status::Success) {
        const Status status = ctx.tick_child(child);
        result = status == Status::Success ? result : status;
      }
    }
    return result;
  }
};

}  // namespace

void add_composites(Registry& registry) {
  registry.add<Chain<Status::Success>>("Sequence", "Ticks children in order until one fails.");
  registry.add<Chain<Status::Failure>>("Fallback", "Ticks children in order until one succeeds.");
  registry.add<Parallel>("Parallel",
                         "Ticks all children. Fails when one fails, succeeds when all have.");
}

}  // namespace poseidon
