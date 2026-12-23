#include <iostream>
#include <memory>

#include "poseidon/registry.hpp"

namespace {
class Follow : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    valve_.set(ctx, level_(ctx));
    return poseidon::Status::Running;
  }

 private:
  poseidon::In<double> level_{this, "level", "What to set the valve to"};
  poseidon::Out<double> valve_{this, "valve", "", poseidon::Ref{"example.valve"}};
};

class Tank : public poseidon::Io {
 public:
  Tank(poseidon::Ingest& ingest, double level) : ingest_{&ingest}, level_{level} {}
  void send(const poseidon::Commands& commands) override {
    ingest_->push("example.level", level_);
    const double valve = commands.value_or("example.valve", 0.0);
    if (valve != valve_) {
      std::cout << "valve " << valve << '\n' << std::flush;
    }
    valve_ = valve;
  }

 private:
  poseidon::Ingest* ingest_;
  double level_;
  double valve_ = 0;
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<Follow>("Follow", "Holds the valve at a level.");
  registry.add({.name = "tank",
                .description = "Has a level of its own, and a valve.",
                .telemetry = {poseidon::shared(
                    poseidon::telemetry("example.level", poseidon::Type::Float, "", 1))},
                .commands = {poseidon::command("example.valve", poseidon::Type::Float, "", 0.5)},
                .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
                  return std::make_unique<Tank>(ingest,
                                                poseidon::from_value<double>(settings.at("level")));
                }});
}
