#include "poseidon/core/api/reply.hpp"

#include <google/protobuf/io/coded_stream.h>

#include <cstdint>

namespace poseidon::api {

std::string sender_in(const std::string& start) {
  constexpr std::uint32_t kHeader = 1U << 3U | 2U;  // the tag of field 1, a message
  google::protobuf::io::CodedInputStream wire{reinterpret_cast<const std::uint8_t*>(start.data()),
                                              static_cast<int>(start.size())};
  std::uint32_t size = 0;
  std::string bytes;
  msg::RequestHeader header;
  const bool whole = wire.ReadTag() == kHeader && wire.ReadVarint32(&size) &&
                     size <= start.size() && wire.ReadString(&bytes, static_cast<int>(size)) &&
                     header.ParseFromString(bytes);
  return whole ? header.principal() : std::string{};
}

}  // namespace poseidon::api
