#include "poseidon/registry.hpp"

namespace {
// Reads an integer narrower than the 64 bits a value holds.
class Count : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return n_(ctx) > 0; }

 private:
  poseidon::In<int> n_{this, "n", "A count."};
};
}  // namespace

POSEIDON_PLUGIN(registry) { registry.add<Count>("Count", "Succeeds while n is above zero."); }
