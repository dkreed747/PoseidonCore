#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "poseidon/core/api/exchange.hpp"
#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/io.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/value.hpp"

namespace poseidon::api {

void show(msg::KeySpec& sent, const Key& key, msg::KeyRole role);
[[nodiscard]] bool show(msg::KeyValue& sent, const Key& key, const Latest& latest,
                        std::size_t room);

class Values {
 public:
  Values(const Registry& registry, std::uint32_t boot);
  void read(const msg::ReadKeysRequest& request, msg::ReadKeysReply& reply,
            const World& world) const;

 private:
  std::vector<const Key*> keys_;
  std::map<std::string, std::size_t, std::less<>> places_;
  std::uint32_t boot_;
};

}  // namespace poseidon::api
