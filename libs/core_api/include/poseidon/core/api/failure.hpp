#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "poseidon/core/engine/failure_recorder.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/value.hpp"

namespace poseidon::api {
namespace msg = triton::v1;

struct Failure {
  std::shared_ptr<const FailureRecord> record;
  std::uint32_t library_id = 0;
  std::uint32_t revision = 0;
  Time at;
};

[[nodiscard]] bool show(msg::GetFailureReply& reply, const Failure& failure, std::size_t last_ticks,
                        const Registry& registry, std::size_t room);

}  // namespace poseidon::api
