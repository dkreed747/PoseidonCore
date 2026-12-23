#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <memory>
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
  registry.add<Hang>("Hang", "Never returns from its first tick.");
  registry.add<Linger>("Linger", "Never returns from its stop.");
  registry.add<Slow>("Slow", "Takes 0.35 s a tick.");
}
