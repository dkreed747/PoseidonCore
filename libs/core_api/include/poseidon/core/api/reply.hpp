#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "poseidon/triton/v1/triton.pb.h"

// Who asks, and how every subject of the API says no.
namespace poseidon::api {
namespace msg = triton::v1;

inline void refuse(msg::ReplyHeader& header, msg::ResultCode code, const std::string& message) {
  header.set_code(code);
  header.set_message(message);
}
// The answer to a mission that does not compile: every reason, a line each.
inline void invalid(msg::ReplyHeader& header, const std::vector<std::string>& why) {
  std::string errors;
  for (const std::string& error : why) {
    errors += error + '\n';
  }
  refuse(header, msg::RESULT_CODE_VALIDATION_FAILED, errors);
}

// Who sent a request, by its first bytes: `kHeaderMax` are enough. Nobody, if they do not begin
// with the header, which is every request's first field, or it is longer than that. Zenoh's threads
// ask this of every request, so it costs the same however large the rest is.
constexpr std::size_t kHeaderMax = 256;
std::string sender_in(std::span<const std::uint8_t> start);

}  // namespace poseidon::api
