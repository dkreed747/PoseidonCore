#include <algorithm>
#include <cstdint>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/team.hpp"

namespace {
using poseidon::In;
using poseidon::Ref;
using poseidon::team::Peer;

class CrewInReach : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override {
    const auto here =
        std::ranges::count_if(peers_(ctx), [](const Peer& peer) { return peer.path.has_value(); });
    return here >= robots_(ctx);
  }

 private:
  In<std::int64_t> robots_{this, "robots", "How many other robots it takes."};
  In<std::vector<Peer>> peers_{this, "peers", "The team.", Ref{"team.peers"}};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<CrewInReach>("CrewInReach", "Succeeds while enough other robots are in reach.");
}
