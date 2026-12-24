#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#include "poseidon/registry.hpp"

namespace {
constexpr std::int64_t kTrapThatHangs = 13;

[[noreturn]] void block() {
  for (;;) {
    std::this_thread::sleep_for(std::chrono::hours{1});
  }
}

class Hang : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override { block(); }
};

class Linger : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& /*ctx*/) override {
    return poseidon::Status::Running;
  }
  void on_stop(poseidon::ReadContext& /*ctx*/, poseidon::StopReason /*why*/) override { block(); }
};

class Slow : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    lamp_.set(ctx, true);
    std::this_thread::sleep_for(std::chrono::milliseconds{350});
    return poseidon::Status::Running;
  }

 private:
  poseidon::Out<bool> lamp_{this, "lamp", "", poseidon::Ref{"example.lamp"}};
  poseidon::In<int> trap_{
      this, "trap", "", 0, [](const poseidon::Value& value) {
        if (value == poseidon::Value{kTrapThatHangs}) {
          block();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{std::get<std::int64_t>(value)});
        return std::string_view{};
      }};
};

class Overrun : public poseidon::Action {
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

class Lamp : public poseidon::Io {
 public:
  explicit Lamp(bool slow_start) : slow_start_{slow_start} {}
  void send(const poseidon::Commands& commands) override {
    if (std::exchange(slow_start_, false)) {
      std::this_thread::sleep_for(std::chrono::milliseconds{350});
    }
    const bool lit = commands.value_or("example.lamp", false);
    if (lit_ && !lit) {
      std::ofstream{"stopped"} << "a test looks for this file";
    }
    lit_ = lit;
  }

 private:
  bool slow_start_;
  bool lit_ = false;
};

class Late : public poseidon::Io {
 public:
  explicit Late(poseidon::Ingest& ingest) : ingest_{&ingest} {}
  void send([[maybe_unused]] const poseidon::Commands& commands) override {
    for (const std::string name : {"awake", "tuned"}) {
      if (std::filesystem::exists(name)) {
        ingest_->push("example." + name, true);
      }
    }
  }

 private:
  poseidon::Ingest* ingest_;
};

class NeedsAwake : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    return awake_(ctx) ? poseidon::Status::Running : poseidon::Status::Failure;
  }

 private:
  poseidon::In<bool> awake_{this, "awake", "", poseidon::Ref{"example.awake"}};
};

class SlowToMake : public poseidon::Condition {
 public:
  SlowToMake() { std::this_thread::sleep_for(std::chrono::milliseconds{1500}); }
  bool evaluate(poseidon::TickContext& /*ctx*/) override { return true; }
};

class Unmakeable : public poseidon::Condition {
 public:
  Unmakeable() { std::abort(); }
  bool evaluate(poseidon::TickContext& /*ctx*/) override { return true; }
};

class Mislabelled : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return flag_(ctx); }

 private:
  poseidon::In<bool> flag_{this, "flag", "", true};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add({.name = "SlowToMake",
                .kind = poseidon::Kind::Condition,
                .description = "Takes 1.5 s to be made.",
                .ports = {},
                .make = poseidon::make<SlowToMake>});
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
                .make = [](poseidon::Ingest&, const poseidon::Settings& settings) {
                  return std::make_unique<Lamp>(settings.contains("slow_start"));
                }});
  registry.add({.name = "Late",
                .description = "Reports awake and tuned while there is a file of that name.",
                .telemetry = {poseidon::telemetry("example.awake", poseidon::Type::Bool, "", 1),
                              poseidon::telemetry("example.tuned", poseidon::Type::Bool, "", 1),
                              poseidon::telemetry("example.never", poseidon::Type::Bool, "")},
                .commands = {},
                .make = [](poseidon::Ingest& ingest, const poseidon::Settings&) {
                  return std::make_unique<Late>(ingest);
                }});
  registry.add<NeedsAwake>("NeedsAwake", "Runs while the platform says it is awake.");
  registry.add<Hang>("Hang", "Never returns from its first tick.");
  registry.add<Linger>("Linger", "Never returns from its stop.");
  registry.add<Slow>("Slow", "Takes 0.35 s a tick.");
  registry.add<Overrun>("Overrun", "Throws after 0.35 s.");
  registry.add<Blink>("Blink", "Lights the lamp, and succeeds in its second tick.");
}
