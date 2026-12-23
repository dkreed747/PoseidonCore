#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <variant>

#include "poseidon/registry.hpp"

namespace {
[[noreturn]] void block() {
  for (;;) {
    std::this_thread::sleep_for(std::chrono::hours{1});
  }
}

// An action whose first tick never returns, like a driver call that blocks.
class Hang : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override { block(); }
};

// An action that runs until it is stopped, and never returns from the stop.
class Linger : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    return poseidon::Status::Running;
  }
  void on_stop(poseidon::ReadContext& /*ctx*/, poseidon::StopReason /*why*/) override { block(); }
};

// An action whose every tick takes three and a half periods.
class Slow : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    lamp_.set(ctx, true);
    std::this_thread::sleep_for(std::chrono::milliseconds{350});
    return poseidon::Status::Running;
  }

 private:
  poseidon::Out<bool> lamp_{this, "lamp", "", poseidon::Ref{"example.lamp"}};
  // A port whose check takes as many milliseconds as its value, and never returns for 13. The Core
  // asks it on the API's thread.
  poseidon::In<int> trap_{
      this, "trap", "", 0, [](const poseidon::Value& value) {
        if (value == poseidon::Value{13}) {
          block();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{std::get<std::int64_t>(value)});
        return std::string_view{};
      }};
};

class Late : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    std::this_thread::sleep_for(std::chrono::milliseconds{350});
    throw std::runtime_error("too late");
  }
};

class Blink : public poseidon::Action {
 public:
  poseidon::Status on_start(poseidon::TickContext& ctx) override {
    lamp_.set(ctx, true);
    return poseidon::Status::Running;
  }
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    return poseidon::Status::Success;
  }

 private:
  poseidon::Out<bool> lamp_{this, "lamp", "", poseidon::Ref{"example.lamp"}};
};

// The vehicle's side. It leaves a file once nobody commands its lamp any more.
class Lamp : public poseidon::Io {
 public:
  void send(const poseidon::Commands& commands) override {
    const bool lit = commands.value_or("example.lamp", false);
    if (lit_ && !lit) {
      std::ofstream{"stopped"} << "a test looks for this file";
    }
    lit_ = lit;
  }

 private:
  bool lit_ = false;
};

// A node that cannot even be made: its constructor ends the process.
class Unmakeable : public poseidon::Condition {
 public:
  Unmakeable() { std::abort(); }
  bool evaluate(poseidon::TickContext& /*ctx*/) override { return true; }
};
// A node whose manifest, written by hand below, leaves out the port its class declares.
class Mislabelled : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return flag_(ctx); }

 private:
  poseidon::In<bool> flag_{this, "flag", "", true};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  // The manifests written by hand: registry.add<Unmakeable> would make one here, at load, and
  // registry.add<Mislabelled> could not get its ports wrong.
  registry.add({.name = "Unmakeable",
                .kind = poseidon::Kind::Condition,
                .description = "Ends the process when it is made.",
                .ports = {},
                .make = poseidon::make<Unmakeable>});
  registry.add({.name = "Mislabelled",
                .kind = poseidon::Kind::Condition,
                .description = "Declares a port its manifest does not list.",
                .ports = {},
                .make = poseidon::make<Mislabelled>});
  registry.add({.name = "Lamp",
                .description = "A lamp.",
                .telemetry = {},
                .commands = {poseidon::command("example.lamp", poseidon::Type::Bool, "", 1)},
                .make = [](poseidon::Ingest&, const poseidon::Settings&) {
                  return std::make_unique<Lamp>();
                }});
  registry.add<Hang>("Hang", "Never returns from its first tick.");
  registry.add<Linger>("Linger", "Never returns from its stop.");
  registry.add<Slow>("Slow", "Takes 0.35 s a tick.");
  registry.add<Late>("Late", "Throws after 0.35 s.");
  registry.add<Blink>("Blink", "Lights the lamp, and succeeds in its second tick.");
}
