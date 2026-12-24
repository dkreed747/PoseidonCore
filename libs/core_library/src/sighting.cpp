#include "poseidon/core/sighting.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace poseidon {
namespace {
constexpr std::string_view kWord = "seen";
}  // namespace

Sighting Sighting::now() {
  const auto wall = std::chrono::system_clock::now().time_since_epoch();
  Sighting now{.wall_seconds = std::chrono::floor<std::chrono::seconds>(wall).count(),
               .seconds_since_boot = 0,
               .boot_id = {}};
  std::ifstream{"/proc/uptime"} >> now.seconds_since_boot;
  std::ifstream{"/proc/sys/kernel/random/boot_id"} >> now.boot_id;
  return now;
}

std::optional<Sighting> Sighting::from_text(std::string_view text) {
  std::istringstream words{std::string{text}};
  std::string word;
  Sighting seen;
  if (!(words >> word >> seen.wall_seconds >> seen.seconds_since_boot) || word != kWord) {
    return std::nullopt;
  }
  words >> seen.boot_id;
  return seen;
}

std::string Sighting::text() const {
  return std::format("{} {} {} {}", kWord, wall_seconds, seconds_since_boot, boot_id);
}

std::expected<std::int64_t, std::string> Sighting::seconds_until(const Sighting& later) const {
  if (!boot_id.empty() && boot_id == later.boot_id) {
    if (later.seconds_since_boot < seconds_since_boot) {
      return std::unexpected{"the record says that it flew later than now"};
    }
    return later.seconds_since_boot - seconds_since_boot;
  }
  const std::int64_t switched_on = later.wall_seconds - later.seconds_since_boot;
  if (switched_on <= wall_seconds + kNotedEverySeconds) {
    return std::unexpected{std::format(
        "by its clock this computer was off for less than {} s, as if the clock had stood still",
        kNotedEverySeconds)};
  }
  return later.wall_seconds - wall_seconds;
}

}  // namespace poseidon
