#pragma once

#include <string>
#include <vector>

#include "poseidon/triton/v1/triton.pb.h"

// How every subject of the API says no.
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

}  // namespace poseidon::api
