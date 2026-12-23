#pragma once

#include <google/protobuf/descriptor.h>

#include <cstdint>

namespace poseidon::triton {

std::uint64_t schema_hash(const google::protobuf::FileDescriptor& schema);

}  // namespace poseidon::triton
