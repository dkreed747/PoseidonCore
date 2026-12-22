#include "poseidon/core/api/replies.hpp"

#include <algorithm>

namespace poseidon::api {

const std::string* Replies::find(const std::string& asked) const {
  const auto found = std::ranges::find(kept_, asked, &decltype(kept_)::value_type::first);
  return found == kept_.end() ? nullptr : &found->second;
}

void Replies::keep(std::string asked, std::string reply) {
  bytes_ += asked.size() + reply.size();
  kept_.emplace_back(std::move(asked), std::move(reply));
  while (kept_.size() > 1 && (kept_.size() > kMaxCount || bytes_ > kMaxBytes)) {
    bytes_ -= kept_.front().first.size() + kept_.front().second.size();
    kept_.pop_front();
  }
}

}  // namespace poseidon::api
