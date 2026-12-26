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

class Proofs {
 public:
  using Time = std::chrono::steady_clock::time_point;
  using Keys = std::map<std::string, std::string, std::less<>>;
  static constexpr std::chrono::seconds kPeriod{30};

  explicit Proofs(Keys keys) : keys_{std::move(keys)} {}

  [[nodiscard]] std::string doubt(std::string_view key, const triton::v1::RequestHeader& header,
                                  std::string_view request, Time now);
  [[nodiscard]] bool first_use(std::string_view principal, std::string_view request);
  [[nodiscard]] std::string newest(Time now);

 private:
  struct Challenge {
    std::string bytes;
    std::set<std::string, std::less<>> used;
  };
  void turn(Time now);

  const Keys keys_;
  std::mutex mutex_;
  Challenge newest_;
  Challenge last_;
  Time made_;
};

}  // namespace poseidon::api
