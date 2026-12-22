#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

#include "poseidon/registry.hpp"

namespace {
// Counts what the device says, with the device's lamp lit, until it has said five things.
class Listen : public poseidon::Action {
 public:
  poseidon::Status on_tick(poseidon::TickContext& ctx) override {
    lamp_.set(ctx, true);
    return beat_(ctx) < 5 ? poseidon::Status::Running : poseidon::Status::Success;
  }

 private:
  poseidon::In<std::int64_t> beat_{this, "beat", "", poseidon::Ref{"example.beat"}};
  poseidon::Out<bool> lamp_{this, "lamp", "", poseidon::Ref{"example.lamp"}};
};

// A device that speaks when it wants to, every 200 ms, and is heard on a thread of its own.
class Device : public poseidon::Io {
 public:
  explicit Device(poseidon::Ingest& ingest) : ingest_{&ingest} {
    ingest_->push("example.beat", std::int64_t{0});
    thread_ = std::jthread{[this](const std::stop_token& stop) { listen(stop); }};
  }
  void send(const poseidon::Commands& commands) override {
    const bool lit = commands.value_or("example.lamp", false);
    if (lit != lit_) {
      std::cout << (lit ? "lamp on\n" : "lamp off\n");
    }
    lit_ = lit;
  }

 private:
  void listen(const std::stop_token& stop) const {
    std::mutex mutex;
    std::condition_variable_any ended;
    std::unique_lock lock{mutex};
    for (std::int64_t beat = 1; !ended.wait_for(lock, stop, std::chrono::milliseconds{200},
                                                [&stop] { return stop.stop_requested(); });
         ++beat) {
      ingest_->push("example.beat", beat);
    }
  }

  poseidon::Ingest* ingest_;
  bool lit_ = false;
  std::jthread thread_;  // last, so it stops before what it uses
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<Listen>("Listen", "Succeeds once the device has said five things.");
  registry.add({.name = "device",
                .description = "Speaks every 200 ms.",
                .telemetry = {poseidon::telemetry("example.beat", poseidon::Type::Int, "", 2)},
                .commands = {poseidon::command("example.lamp", poseidon::Type::Bool, "", 1)},
                .make = [](poseidon::Ingest& ingest, const poseidon::Settings& /*settings*/) {
                  return std::make_unique<Device>(ingest);
                }});
}
