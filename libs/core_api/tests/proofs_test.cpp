#include "poseidon/core/api/proofs.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

#include "poseidon/triton/proof.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using namespace std::chrono_literals;
using poseidon::api::Proofs;

const std::string kKey = "poseidon/x/v1/execution/start";
const std::string kSecret(32, 's');
constexpr Proofs::Time kNow{1h};

struct Asked {
  msg::RequestHeader header;
  std::string bytes;
};
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
Asked ask(const std::string& name, const std::string& challenge,
          const std::string& secret = kSecret) {
  msg::StartMissionRequest request;
  request.mutable_header()->set_principal(name);
  request.mutable_header()->set_challenge(challenge);
  return {.header = request.header(),
          .bytes = poseidon::triton::proven(kKey, request.SerializeAsString(), secret)};
}

TEST(Proofs, OnlyANameWithASecretNeedsOne) {
  Proofs proofs{{{"lead", poseidon::triton::public_key(kSecret)}}};
  EXPECT_EQ(proofs.doubt(kKey, ask("other", "").header, "", kNow), "");
  EXPECT_NE(proofs.doubt(kKey, ask("lead", "").header, "", kNow), "");
  const Asked good = ask("lead", proofs.newest(kNow));
  EXPECT_EQ(proofs.doubt(kKey, good.header, good.bytes, kNow), "");
  const Asked bad = ask("lead", proofs.newest(kNow), std::string(32, 't'));
  EXPECT_NE(proofs.doubt(kKey, bad.header, bad.bytes, kNow), "");
}

TEST(Proofs, AChallengeLastsFrom30SecondsToAMinute) {
  Proofs proofs{{{"lead", poseidon::triton::public_key(kSecret)}}};
  const Asked asked = ask("lead", proofs.newest(kNow));
  EXPECT_EQ(proofs.doubt(kKey, asked.header, asked.bytes, kNow + 59s), "");
  EXPECT_NE(proofs.doubt(kKey, asked.header, asked.bytes, kNow + 89s), "");
}

TEST(Proofs, AQuietHourEndsBothChallenges) {
  Proofs proofs{{{"lead", poseidon::triton::public_key(kSecret)}}};
  const Asked asked = ask("lead", proofs.newest(kNow));
  EXPECT_NE(proofs.doubt(kKey, asked.header, asked.bytes, kNow + 1h), "");
}

TEST(Proofs, AProofIsUsedOnceAlsoWhenItsChallengeIsTheOlderOne) {
  Proofs proofs{{{"lead", poseidon::triton::public_key(kSecret)}}};
  const Asked first = ask("lead", proofs.newest(kNow));
  EXPECT_TRUE(proofs.first_use("lead", first.bytes));
  EXPECT_FALSE(proofs.first_use("lead", first.bytes));
  EXPECT_NE(proofs.newest(kNow + 31s), first.header.challenge());
  EXPECT_FALSE(proofs.first_use("lead", first.bytes));
}
}  // namespace
