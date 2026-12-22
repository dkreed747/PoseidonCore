#pragma once

#include <cstddef>
#include <deque>
#include <string>
#include <utility>

namespace poseidon::api {

// The last replies to commands, for a client that got none and asks again. Bounded by count and by
// size: the oldest go first, and the newest always stays.
class Replies {
 public:
  static constexpr std::size_t kMaxCount = 64;
  static constexpr std::size_t kMaxBytes = 1024UL * 1024;

  // The serialized reply to the request known by `asked`, or null.
  [[nodiscard]] const std::string* find(const std::string& asked) const;
  void keep(std::string asked, std::string reply);

 private:
  std::deque<std::pair<std::string, std::string>> kept_;  // the oldest first
  std::size_t bytes_ = 0;                                 // of all of them
};

}  // namespace poseidon::api
