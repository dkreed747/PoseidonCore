#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace poseidon {

enum class Role : std::uint8_t { Observer = 0, Operator = 1, Supervisor = 2 };

struct Rights {
  std::vector<std::string> act;
  std::vector<std::string> act_alone;
};

struct Roster {
  double lease_seconds = 10;
  std::optional<double> alone_after_seconds;
  std::map<std::string, Role, std::less<>> principals;
  std::map<std::string, std::uint8_t, std::less<>> numbers;
  std::map<std::string, std::string, std::less<>> keys;
  std::map<std::string, Rights, std::less<>> rights;
  std::optional<std::vector<std::string>> succession;
  bool trust_names = false;
};
std::expected<Roster, std::string> roster_from_yaml(std::string_view text);

class Authority {
 public:
  using Time = std::chrono::steady_clock::time_point;
  enum class Lease : std::uint8_t { Unheld, Held, Lapsed };

  Authority(Roster roster, Time started) : roster_{std::move(roster)}, heard_{started} {}

  void heard(std::string_view name, Time now);
  void alone_from(Time now) { alone_from_ = std::max(alone_from_, now); }
  [[nodiscard]] std::string refused(std::string_view name, Time now) const;
  [[nodiscard]] std::string refused(std::string_view name, Time now,
                                    std::string_view operation) const;
  std::string hand(std::string_view from, std::string_view next, Time now);

  [[nodiscard]] const std::string& holder() const { return holder_; }
  [[nodiscard]] Lease lease(Time now) const;
  [[nodiscard]] std::chrono::duration<double> lease_length() const {
    return std::chrono::duration<double>{roster_.lease_seconds};
  }

 private:
  [[nodiscard]] std::string barred(std::string_view name, std::string_view other) const;
  [[nodiscard]] std::string kept_from(std::string_view name, Time now) const;
  [[nodiscard]] bool alone(Time now) const;

  Roster roster_;
  std::string holder_;
  Time heard_;
  Time alone_from_;
};

}  // namespace poseidon
