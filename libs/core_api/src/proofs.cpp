#include "poseidon/core/api/proofs.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

#include "poseidon/triton/proof.hpp"

namespace poseidon::api {

void Proofs::count(Verdict& verdict, const std::string& challenge, Time now) {
  const std::array<Challenge*, 2> known{&newest_, &last_};
  const auto* const found = std::ranges::find(known, challenge, &Challenge::bytes);
  if (challenge.empty() || found == known.end() || now - (*found)->made >= kLasts) {
    verdict.doubt = "the proof is too old: make it with the challenge of this reply";
    return;
  }
  verdict.is_first = (*found)->used.insert(verdict.proof).second;
}

Verdict Proofs::check(std::string_view key, const triton::v1::RequestHeader& header,
                      std::string_view request, Time now) {
  Verdict verdict;
  verdict.principal = header.principal();
  if (verdict.principal.empty()) {
    return verdict;
  }
  const auto key_of = keys_.find(verdict.principal);
  const bool needs_proof = key_of != keys_.end();
  if (needs_proof) {
    verdict.proof = triton::proof_in(request);
    if (verdict.proof.empty()) {
      verdict.doubt = std::format(
          "'{}' has a key here, and the request does not prove the name: it needs the secret of "
          "that key",
          verdict.principal);
    } else if (!triton::is_proven(key, request, key_of->second)) {
      verdict.doubt = std::format("the secret is not the one of '{}' here", verdict.principal);
    }
  }
  const std::scoped_lock lock{mutex_};
  if (newest_.bytes.empty() || now - newest_.made >= kNewest) {
    last_ = std::exchange(newest_, {.bytes = triton::random_bytes(16), .made = now, .used = {}});
  }
  if (needs_proof && verdict.doubt.empty()) {
    count(verdict, header.challenge(), now);
  }
  if (header.challenge() != newest_.bytes) {
    verdict.next_challenge = newest_.bytes;
  }
  return verdict;
}

}  // namespace poseidon::api
