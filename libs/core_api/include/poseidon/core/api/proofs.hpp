#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>

#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

struct Verdict {
  std::string principal;
  std::string doubt;
  std::string proof;
  bool is_first = true;
  std::string next_challenge;

  [[nodiscard]] std::string heard() const {
    return doubt.empty() && is_first ? principal : std::string{};
  }
};

class Proofs {
 public:
  using Time = std::chrono::steady_clock::time_point;
  using Keys = std::map<std::string, std::string, std::less<>>;
  static constexpr std::chrono::seconds kNewest{30};
  static constexpr std::chrono::seconds kLasts{60};

  explicit Proofs(Keys keys) : keys_{std::move(keys)} {}

  [[nodiscard]] Verdict check(std::string_view key, const triton::v1::RequestHeader& header,
                              std::string_view request, Time now);
  [[nodiscard]] bool has_key(std::string_view name) const { return keys_.contains(name); }

 private:
  struct Challenge {
    std::string bytes;
    Time made;
    std::set<std::string, std::less<>> used;
  };
  void count(Verdict& verdict, const std::string& challenge, Time now);

  const Keys keys_;
  std::mutex mutex_;
  Challenge newest_;
  Challenge last_;
};

}  // namespace poseidon::api
