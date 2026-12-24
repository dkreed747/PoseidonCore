#include "poseidon/core/sighting.hpp"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <expected>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace poseidon {
namespace {
constexpr std::string_view kWord = "seen";
}  // namespace

Sighting Sighting::now() {
  timespec uptime{};
  if (clock_gettime(CLOCK_BOOTTIME, &uptime) != 0) {
    throw std::runtime_error("cannot read how long this computer is up");
  }
  const auto wall = std::chrono::system_clock::now().time_since_epoch();
  Sighting now{.wall_seconds = std::chrono::floor<std::chrono::seconds>(wall).count(),
               .seconds_since_boot = uptime.tv_sec,
               .boot_id = {}};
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
    return later.seconds_since_boot - seconds_since_boot;
  }
  const std::int64_t switched_on = later.wall_seconds - later.seconds_since_boot;
  if (switched_on <= wall_seconds) {
    return std::unexpected{"the clock of this computer stood still or went back while it was off"};
  }
  return later.wall_seconds - wall_seconds;
}

}  // namespace poseidon
