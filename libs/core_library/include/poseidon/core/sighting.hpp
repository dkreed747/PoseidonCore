#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace poseidon {

struct Sighting {
  static constexpr std::int64_t kNotedEverySeconds = 10;

  std::int64_t wall_seconds = 0;
  std::int64_t seconds_since_boot = 0;
  std::string boot_id;

  static Sighting now();
  static std::optional<Sighting> from_text(std::string_view text);
  [[nodiscard]] std::string text() const;
  [[nodiscard]] std::expected<std::int64_t, std::string> seconds_until(const Sighting& later) const;

  friend bool operator==(const Sighting&, const Sighting&) = default;
};

}  // namespace poseidon
