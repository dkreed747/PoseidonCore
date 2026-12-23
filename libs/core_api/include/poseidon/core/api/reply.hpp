#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {
namespace msg = triton::v1;

bool is_utf8(const std::string& text);
std::string as_utf8(std::string text);

inline void refuse(msg::ReplyHeader& header, msg::ResultCode code, const std::string& message) {
  header.set_code(code);
  header.set_message(as_utf8(message));
}
inline void invalid(msg::ReplyHeader& header, const std::vector<std::string>& why) {
  std::string errors;
  for (const std::string& error : why) {
    errors += error + '\n';
  }
  refuse(header, msg::RESULT_CODE_VALIDATION_FAILED, errors);
}

std::string bytes_within_limit(const google::protobuf::Message& reply,
                               const msg::Operation& operation);

constexpr std::size_t kHeaderMax = 256;
std::string sender_in(std::span<const std::uint8_t> start);

}  // namespace poseidon::api
