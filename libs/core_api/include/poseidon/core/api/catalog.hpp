#pragma once

#include <cstdint>

#include "poseidon/core/api.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {
namespace msg = triton::v1;

// catalog/*: who this Core is, and the node types and value types a mission can use.
class Catalog {
 public:
  // The registry and the library must outlive this. Throws std::invalid_argument on an id that is
  // not a UUID or a name that Identity does not allow.
  Catalog(const Registry& registry, const MissionLibrary& library, const Identity& identity);
  void identity(const msg::GetIdentityRequest& request, msg::GetIdentityReply& reply) const;
  void nodes(const msg::ListNodesRequest& request, msg::ListNodesReply& reply) const;
  void keys(const msg::ListKeysRequest& request, msg::ListKeysReply& reply) const;
  void types(const msg::ListTypesRequest& request, msg::ListTypesReply& reply) const;
  // Differs after every start of the Core.
  [[nodiscard]] std::uint32_t boot() const { return whoami_.boot(); }

 private:
  const Registry* registry_;
  const MissionLibrary* library_;
  msg::GetIdentityReply whoami_;
};

}  // namespace poseidon::api
