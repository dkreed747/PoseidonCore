#include "poseidon/core/api/values.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/api/reply.hpp"
#include "poseidon/triton/values.hpp"

namespace poseidon::api {
namespace {
std::optional<std::uint64_t> whole_ms(double seconds) {
  const double most = std::ceil(seconds * 1000);
  return most < 0x1p63 ? std::optional{static_cast<std::uint64_t>(most)} : std::nullopt;
}
}  // namespace

void show(msg::KeySpec& sent, const Key& key, msg::KeyRole role) {
  sent.set_name(key.name);
  triton::to_wire(key.type, *sent.mutable_type());
  sent.set_role(role);
  sent.set_description(key.description);
  if (const auto most = whole_ms(key.max_age_s)) {
    sent.set_max_age_ms(*most);
  }
  sent.set_shared(key.shared_max_age_s.has_value());
  if (const auto most = key.shared_max_age_s.and_then(whole_ms)) {
    sent.set_shared_max_age_ms(*most);
  }
}

bool show(msg::KeyValue& sent, const Key& key, const Latest& latest, std::size_t room) {
  sent.set_key(key.name);
  if (std::isfinite(latest.age)) {
    sent.set_age_ms(static_cast<std::uint64_t>(std::llround(std::max(latest.age, 0.0) * 1000)));
  }
  return !latest.in_force ||
         triton::to_wire(latest.in_force->value(), key.type, *sent.mutable_value(), room);
}

Values::Values(const Registry& registry, std::uint32_t boot) : boot_{boot} {
  for (const DeclaredKey& declared : declared_keys(registry)) {
    places_.emplace(declared.key->name, keys_.size());
    keys_.push_back(declared.key);
  }
}

void Values::read(const msg::ReadKeysRequest& request, msg::ReadKeysReply& reply,
                  const World& world) const {
  std::vector<std::size_t> places;
  for (const std::string& wanted : request.keys()) {
    const auto found = places_.find(wanted);
    if (found == places_.end()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND,
             std::format("this Core has no key '{}'. catalog/keys lists them", wanted));
      return;
    }
    places.push_back(found->second);
  }
  if (places.empty()) {
    places.resize(keys_.size());
    std::ranges::iota(places, 0);
  }
  const std::size_t most =
      msg::ReadKeysRequest::descriptor()->options().GetExtension(msg::operation).reply_max();
  std::size_t bytes = 0;
  for (const std::size_t place : places) {
    msg::KeyValue& sent = *reply.add_values();
    const bool fits =
        show(sent, *keys_[place], world.in_order_of_declared_keys.at(place), most - bytes);
    bytes += sent.ByteSizeLong();
    if (!fits || bytes > most) {
      const std::string key = sent.key();
      reply.clear_values();
      refuse(*reply.mutable_header(), msg::RESULT_CODE_UNSUPPORTED,
             std::format("with '{}' the values are over the {} bytes of a reply: name fewer keys",
                         key, most));
      return;
    }
  }
  reply.set_boot(boot_);
  reply.set_tick(world.tick);
}

}  // namespace poseidon::api
