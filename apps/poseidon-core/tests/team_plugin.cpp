#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/team.hpp"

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

std::string flies(std::optional<poseidon::team::MissionState> mission) {
  using enum poseidon::team::MissionState;
  if (mission == Recovering) {
    return ", recovering";
  }
  return mission == Running ? ", running" : ", not running";
}

class RollCall : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    std::string all = "peers:";
    for (const poseidon::team::Peer& peer : peers_(ctx)) {
      all += " " + peer.name + (peer.role.empty() ? "" : " the " + peer.role);
      all += peer.path && peer.direct ? " in reach" : " out of reach";
      all += flies(peer.mission);
      all += peer.holder
                 ? ", held by " + std::to_string(peer.holder->number) + " " + peer.holder->name
                 : ", held by nobody";
      all += peer.speaks_in_s ? ", silent" : "";
    }
    if (all != said_) {
      std::cout << all << '\n' << std::flush;
    }
    said_ = all;
    return poseidon::Status::Running;
  }

 private:
  poseidon::In<std::vector<poseidon::team::Peer>> peers_{this, "peers", "",
                                                         poseidon::Ref{"team.peers"}};
  std::string said_;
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
  registry.add<RollCall>("RollCall", "Says who is in the team when that changes.");
  registry.add({.name = "tank",
                .description = "Has a level of its own, and a valve.",
                .telemetry = {poseidon::shared(
                    poseidon::telemetry("example.level", poseidon::Type::Float, "", 1), 1)},
                .commands = {poseidon::command("example.valve", poseidon::Type::Float, "", 0.5)},
                .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
                  return std::make_unique<Tank>(ingest,
                                                poseidon::from_value<double>(settings.at("level")));
                }});
}
