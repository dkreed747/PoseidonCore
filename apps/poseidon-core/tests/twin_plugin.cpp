#include <memory>

#include "poseidon/platform.hpp"
#include "poseidon/registry.hpp"

namespace {
class Ready : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& /*ctx*/) override { return true; }
};
}  // namespace

// A second platform adapter: it declares the keys the simulator declares, and does nothing. And
// a node, so that a mission can fly with only these two plugins.
POSEIDON_PLUGIN(registry) {
  registry.add({.name = "Ready",
                .kind = poseidon::Kind::Condition,
                .description = "Always true.",
                .ports = {},
                .make = poseidon::make<Ready>});
  registry.add(poseidon::IoManifest{
      .name = "twin",
      .description = "Declares the platform profile.",
      .telemetry = poseidon::platform_telemetry(),
      .commands = poseidon::platform_commands(),
      .make = [](poseidon::Ingest& /*ingest*/, const poseidon::Settings& /*settings*/) {
        return std::make_unique<poseidon::Io>();
      }});
}
