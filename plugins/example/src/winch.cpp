#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "poseidon/registry.hpp"

namespace {
using poseidon::In;
using poseidon::Out;
using poseidon::Ref;
using poseidon::Status;

// docs: behavior
// The check of a port: words that follow "must be", or nothing when the value is fine.
std::string_view above_zero(const poseidon::Value& value) {
  return std::get<double>(value) > 0 ? "" : "above zero";
}

// Winds the cable in or out until `to` metres are out.
class MoveCable : public poseidon::Action {
 public:
  Status on_tick(poseidon::TickContext& ctx) override {
    const double left = to_(ctx) - cable_(ctx);
    if (std::abs(left) < 0.05) {
      command_.set(ctx, 0);
      return Status::Success;
    }
    const double most = speed_(ctx);
    command_.set(ctx, std::clamp(left, -most, most));  // slower as it gets there
    return Status::Running;
  }

 private:
  In<double> to_{this, "to", "How much cable to have out, metres."};
  In<double> speed_{this, "speed", "The fastest to wind, m/s.", 0.5, above_zero};
  In<double> cable_{this, "cable", "How much is out, metres.", Ref{"winch.cable"}};
  Out<double> command_{this, "command", "m/s, positive is out.", Ref{"winch.speed"}};
};
// docs: end behavior

// docs: fresh
// Succeeds while the winch has said something in the last `within` seconds.
class WinchAnswers : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override {
    const auto cable = cable_.sample(ctx);
    return cable.value != nullptr && cable.age < within_(ctx);
  }

 private:
  In<double> cable_{this, "cable", "How much is out, metres.", Ref{"winch.cable"}};
  In<double> within_{this, "within", "Seconds.", 0.5, above_zero};
};
// docs: end fresh

// docs: progress
// Waits until it has waited `seconds` in all, for example while a sensor hangs in the water.
class Soak : public poseidon::Action {
 public:
  Status on_start(poseidon::TickContext& ctx) override {
    last_ = ctx.now();  // a plain member is set here. soaked_ is not
    return on_tick(ctx);
  }
  Status on_tick(poseidon::TickContext& ctx) override {
    *soaked_ += ctx.now() - last_;
    last_ = ctx.now();
    return *soaked_ >= seconds_(ctx) ? Status::Success : Status::Running;
  }

 private:
  In<double> seconds_{this, "seconds", "How long to wait."};
  poseidon::State<double> soaked_{this};  // seconds so far. The Core keeps it
  double last_ = 0;
};
// docs: end progress

// docs: device
// Stands in for the driver of your device, so that this page needs none.
struct Winch {
  bool plugged_in = true;
  double speed = 0;  // m/s, positive is out
  double out = 0;    // metres

  void run(double seconds) { out = std::max(0.0, out + (speed * seconds)); }
  // Nothing when the device does not answer.
  [[nodiscard]] std::optional<double> read() const {
    return plugged_in ? std::optional{out} : std::nullopt;
  }
};
// docs: end device

// docs: io
// Tells the Core how much cable is out, and the winch how fast to wind.
class WinchIo : public poseidon::Io {
 public:
  WinchIo(poseidon::Ingest& ingest, const poseidon::Settings& settings) : ingest_{&ingest} {
    for (const auto& [name, value] : settings) {
      const auto number = poseidon::coerce(value, poseidon::Type::Float);
      if (name != "max_speed" || !number || !(std::get<double>(*number) > 0)) {
        throw std::invalid_argument("winch: its one setting is max_speed, m/s, above zero");
      }
      max_speed_ = std::get<double>(*number);
    }
    report();  // so that the first tick of a mission finds a value
  }

  // The Core calls this after every tick. It must not wait for the device.
  void send(const poseidon::Commands& commands) override {
    winch_.run(commands.now() - last_.value_or(commands.now()));
    last_ = commands.now();

    const poseidon::Value* speed = commands.get("winch.speed");
    if (speed != nullptr && std::isfinite(std::get<double>(*speed))) {
      winch_.speed = std::clamp(std::get<double>(*speed), -max_speed_, max_speed_);
    } else {
      winch_.speed = 0;  // nobody commands it: stop
    }
    report();
  }

  Winch& winch() { return winch_; }  // for the tests

 private:
  void report() {
    if (const auto out = winch_.read()) {
      ingest_->push("winch.cable", *out);
    }  // else push nothing. The last value gets too old, and nodes see that
  }
  poseidon::Ingest* ingest_;
  Winch winch_;
  double max_speed_ = 0.5;
  std::optional<double> last_;
};
// docs: end io

// docs: register
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add<MoveCable>("MoveCable", "Winds the cable until `to` metres are out.");
  registry.add<WinchAnswers>("WinchAnswers", "Succeeds while the winch answers.");
  registry.add<Soak>("Soak", "Waits, and goes on where it was when its mission does.");
  registry.add(poseidon::IoManifest{
      .name = "winch",
      .description = "A winch with a sensor on its cable.",
      // A value holds for 2 s and a command for 1 s. The command has no failsafe: WinchIo stops
      // the winch itself.
      .telemetry = {poseidon::telemetry("winch.cable", poseidon::Type::Float,
                                        "How much cable is out, metres", 2)},
      .commands = {poseidon::command("winch.speed", poseidon::Type::Float,
                                     "m/s, positive winds the cable out", 1, std::nullopt)},
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
        return std::make_unique<WinchIo>(ingest, settings);
      }});
}
// docs: end register
