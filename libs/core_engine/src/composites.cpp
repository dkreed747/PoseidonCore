#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>

#include "poseidon/core/engine/composite.hpp"
#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

// Sequence and Fallback: ticks children in order while they return `pass`. With memory it goes past
// those that have, without it every tick starts from the first child.
template <Status pass>
class Chain : public Composite {
 public:
  Status tick_children(CompositeContext& ctx) override {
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

std::string_view at_least_one(const Value& value) {
  return std::get<std::int64_t>(value) >= 1 ? "" : "1 or more";
}

class Parallel : public Composite {
 public:
  Status tick_children(CompositeContext& ctx) override {
    const auto children = static_cast<std::int64_t>(ctx.child_count());
    const std::int64_t needed = successes_(ctx).value_or(children);
    if (needed > children) {  // from a key: the compiler refuses such a literal
      throw std::runtime_error(
          std::format("port 'successes' is {}, with {} children", needed, children));
    }
    // This many failures end it: `failures`, or sooner if they leave too few that can succeed.
    const std::int64_t enough = std::min(failures_(ctx).value_or(children), children - needed + 1);
    const bool memory = memory_(ctx);
    std::int64_t succeeded = 0;
    std::int64_t failed = 0;
    for (std::size_t child = 0; child < ctx.child_count(); ++child) {
      const std::optional<Status> ended = memory ? ctx.child_result(child) : std::nullopt;
      const Status status = ended ? *ended : ctx.tick_child(child);
      if (status == Status::Success && ++succeeded == needed) {
        return Status::Success;
      }
      if (status == Status::Failure && ++failed == enough) {
        return Status::Failure;
      }
    }
    return Status::Running;
  }

 private:
  In<std::optional<std::int64_t>> successes_{
      this, "successes", "How many children must succeed. Left out: all of them.", at_least_one};
  In<std::optional<std::int64_t>> failures_{
      this, "failures",
      "How many failed children fail it. Left out: as many as leave too few that can succeed.",
      at_least_one};
  In<bool> memory_{this, "memory",
                   "A child that has ended counts and is not run again. False: every child runs in "
                   "every tick, and only what it returns in that tick counts.",
                   true};
};

}  // namespace

void add_composites(Registry& registry) {
  registry.add<Chain<Status::Success>>("Sequence", "Ticks children in order until one fails.");
  registry.add<Chain<Status::Failure>>("Fallback", "Ticks children in order until one succeeds.");
  registry.add<Parallel>("Parallel",
                         "Ticks all children together until all, or `successes` of them, succeed. "
                         "Fails when `failures` of them have, or too few can still succeed.");
}

}  // namespace poseidon
