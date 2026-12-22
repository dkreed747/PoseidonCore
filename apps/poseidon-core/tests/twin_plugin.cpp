#include <memory>

#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

namespace {
class Ready : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& /*ctx*/) override { return true; }
};
}  // namespace

// A second platform adapter: it declares the keys the simulator declares and a text, which no
// track can hold, and does nothing. And a node, so that a mission can fly with only these two
// plugins.
POSEIDON_PLUGIN(registry) {
  registry.add<Ready>("Ready", "Always true.");
  registry.add(poseidon::IoManifest{
      .name = "twin",
      .description = "Declares the platform profile.",
      .telemetry = (uuv::platform() +
                    marine::Keys{.telemetry = {poseidon::telemetry(
                                     "twin.label", poseidon::Type::String, "Never written")},
                                 .commands = {}})
                       .telemetry,
      .commands = uuv::platform().commands,
      .make = [](poseidon::Ingest& /*ingest*/, const poseidon::Settings& /*settings*/) {
        return std::make_unique<poseidon::Io>();
      }});
}
