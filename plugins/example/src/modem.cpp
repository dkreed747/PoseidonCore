#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"

namespace {
// docs: device
// Stands in for the driver of your modem, so that this page needs none. All the modems of this
// program hear each other.
class Modem {
 public:
  using Heard = std::function<void(const std::vector<std::byte>&)>;  // called from any thread
  explicit Modem(Heard heard) : heard_{std::move(heard)} {
    const std::scoped_lock lock{air().mutex};
    air().modems.insert(this);
  }
  Modem(const Modem&) = delete;
  Modem& operator=(const Modem&) = delete;
  Modem(Modem&&) = delete;
  Modem& operator=(Modem&&) = delete;
  ~Modem() {
    const std::scoped_lock lock{air().mutex};
    air().modems.erase(this);
  }
  void send(const std::vector<std::byte>& frame) const {
    const std::scoped_lock lock{air().mutex};
    for (const Modem* other : air().modems) {
      if (other != this) {
        other->heard_(frame);
      }
    }
  }

 private:
  struct Air {
    std::mutex mutex;
    std::set<const Modem*> modems;
  };
  static Air& air() {
    static Air all;
    return all;
  }
  Heard heard_;
};
// docs: end device

// docs: link
// A modem that sends a frame of 64 bytes at most, once every `every` seconds.
class ModemLink : public poseidon::Link {
 public:
  ModemLink(poseidon::Mesh& mesh, const poseidon::Settings& settings)
      : mesh_{&mesh},
        every_{seconds(settings)},
        modem_{[&mesh](const std::vector<std::byte>& frame) { mesh.hear(frame); }},
        speaks_{[this](const std::stop_token& stop) { speak(stop); }} {}

  [[nodiscard]] poseidon::Capacity capacity() const override {
    return {.frame = 64, .turn_s = every_.count(), .air_s = 0.01};
  }

 private:
  using Seconds = std::chrono::duration<double>;

  static Seconds seconds(const poseidon::Settings& settings) {
    Seconds every{0.5};
    for (const auto& [name, value] : settings) {
      const auto number = poseidon::coerce(value, poseidon::Type::Float);
      if (name != "every" || !number || !(std::get<double>(*number) > 0) ||
          std::get<double>(*number) > 3600) {
        throw std::invalid_argument("its one setting is every, seconds, above zero, 3600 at most");
      }
      every = Seconds{std::get<double>(*number)};
    }
    return every;
  }

  // Runs until the link is destroyed, which ends it and waits for it.
  void speak(const std::stop_token& stop) {
    std::mutex mutex;
    std::condition_variable_any ended;
    std::unique_lock lock{mutex};
    // A driver that throws is caught in here. No exception may leave this thread.
    while (!ended.wait_for(lock, stop, every_, [&stop] { return stop.stop_requested(); })) {
      modem_.send(mesh_->next_frame());  // asked for now, so it is the newest
    }
  }

  poseidon::Mesh* mesh_;
  Seconds every_;
  Modem modem_;
  std::jthread speaks_;  // last, so it ends before what it uses
};
// docs: end link
}  // namespace

// docs: register
POSEIDON_PLUGIN(registry) {
  registry.add(
      poseidon::LinkManifest{.name = "modem",
                             .description = "A modem that sends 64 bytes at a time.",
                             .make = [](poseidon::Mesh& mesh, const poseidon::Settings& settings) {
                               return std::make_unique<ModemLink>(mesh, settings);
                             }});
}
// docs: end register
