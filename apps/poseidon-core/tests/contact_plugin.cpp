#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

namespace {
class Lookout : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    const auto sample = contact_.sample(ctx);
    const marine::Contact* seen = sample.value;
    const bool is_news = std::exchange(saw_, seen != nullptr) != (seen != nullptr);
    if (is_news && seen == nullptr) {
      std::cout << "no contact\n" << std::flush;
    } else if (is_news) {
      std::cout << std::format("contact {} at {:.4f} {:.4f}, {:.2f} s old\n", seen->id,
                               seen->position.latitude, seen->position.longitude, sample.age)
                << std::flush;
    }
    return poseidon::Status::Running;
  }

 private:
  poseidon::In<std::optional<marine::Contact>> contact_{this, "contact", "What to look at"};
  std::optional<bool> saw_;
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<Lookout>("Lookout", "Says when it sees a contact and when it no longer does.");
  registry.add({.name = "blind",
                .description = "A robot without a detector, which reads what others see.",
                .telemetry = marine::detector().telemetry,
                .commands = {},
                .make = [](poseidon::Ingest& /*ingest*/, const poseidon::Settings& /*settings*/) {
                  return std::make_unique<poseidon::Io>();
                }});
}
