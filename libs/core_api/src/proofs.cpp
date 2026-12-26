#include "poseidon/core/api/proofs.hpp"

#include <format>
#include <random>
#include <utility>

#include "poseidon/triton/proof.hpp"

namespace poseidon::api {
namespace {
std::string random_bytes() {
  std::random_device device;
  std::string bytes(16, '\0');
  for (char& byte : bytes) {
    byte = static_cast<char>(device());
  }
  return bytes;
}
}  // namespace

void Proofs::turn(Time now) {
  if (!newest_.bytes.empty() && now - made_ < kPeriod) {
    return;
  }
  const bool last_is_too_old = now - made_ >= 2 * kPeriod;
  last_ = last_is_too_old ? Challenge{} : std::move(newest_);
  newest_ = {.bytes = random_bytes(), .used = {}};
  made_ = now;
}

std::string Proofs::newest(Time now) {
  const std::scoped_lock lock{mutex_};
  turn(now);
  return newest_.bytes;
}

std::string Proofs::doubt(std::string_view key, const triton::v1::RequestHeader& header,
                          std::string_view request, Time now) {
  const auto key_of = keys_.find(header.principal());
  if (key_of == keys_.end()) {
    return {};
  }
  if (triton::proof_in(request).empty()) {
    return std::format(
        "'{}' has a key here, and the request does not prove the name: it needs the secret of that "
        "key",
        key_of->first);
  }
  {
    const std::scoped_lock lock{mutex_};
    turn(now);
    const std::string& challenge = header.challenge();
    if (challenge.empty() || (challenge != newest_.bytes && challenge != last_.bytes)) {
      return "the proof is too old: make it with the challenge of this reply";
    }
  }
  return triton::is_proven(key, request, key_of->second)
             ? std::string{}
             : std::format("the secret is not the one of '{}' here", key_of->first);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
bool Proofs::first_use(std::string_view principal, std::string_view request) {
  const std::string_view proof = triton::proof_in(request);
  const std::scoped_lock lock{mutex_};
  return !keys_.contains(principal) ||
         (!last_.used.contains(proof) && newest_.used.emplace(proof).second);
}

}  // namespace poseidon::api
