#include "poseidon/triton/schema.hpp"

#include <google/protobuf/descriptor.pb.h>

namespace poseidon::triton {

// https://datatracker.ietf.org/doc/html/rfc9923
std::uint64_t schema_hash(const google::protobuf::FileDescriptor& schema) {
  constexpr std::uint64_t kBasis = 14695981039346656037U;
  constexpr std::uint64_t kPrime = 1099511628211U;
  google::protobuf::FileDescriptorProto uncommented;
  schema.CopyTo(&uncommented);
  std::uint64_t hash = kBasis;
  for (const char byte : uncommented.SerializeAsString()) {
    hash = (hash ^ static_cast<std::uint8_t>(byte)) * kPrime;
  }
  return hash;
}

}  // namespace poseidon::triton
