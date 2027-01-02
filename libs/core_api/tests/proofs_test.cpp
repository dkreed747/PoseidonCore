#include "poseidon/core/api/proofs.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

#include "poseidon/triton/proof.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using namespace std::chrono_literals;
using poseidon::api::Proofs;
using poseidon::api::Verdict;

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

struct ProofsTest : testing::Test {
  Verdict check(const Asked& asked, Proofs::Time now = kNow) {
    return proofs.check(kKey, asked.header, asked.bytes, now);
  }
  std::string newest(Proofs::Time now = kNow) { return check(ask("lead", ""), now).next_challenge; }
  Proofs proofs{{{"lead", poseidon::triton::public_key(kSecret)}}};
};

TEST_F(ProofsTest, OnlyANameWithAKeyNeedsAProof) {
  EXPECT_EQ(check(ask("other", "")).heard(), "other");
  EXPECT_NE(check(ask("lead", "")).doubt, "");
  EXPECT_EQ(check(ask("lead", newest())).heard(), "lead");
  EXPECT_NE(check(ask("lead", newest(), std::string(32, 't'))).doubt, "");
  EXPECT_EQ(check(ask("", "")).next_challenge, "");
}

TEST_F(ProofsTest, AChallengeIsNewestFor30SecondsAndLastsForAMinute) {
  const std::string first = newest();
  EXPECT_EQ(check(ask("lead", first), kNow + 29s).next_challenge, "");
  const std::string second = newest(kNow + 30s);
  EXPECT_NE(second, first);
  const Verdict late = check(ask("lead", first), kNow + 59s);
  EXPECT_EQ(late.doubt, "");
  EXPECT_EQ(late.next_challenge, second);
  EXPECT_NE(check(ask("lead", first), kNow + 60s).doubt, "");
}

TEST_F(ProofsTest, ALateTurnMakesNoChallengeLastLonger) {
  const std::string first = newest();
  EXPECT_NE(newest(kNow + 59s), first);
  EXPECT_NE(check(ask("lead", first), kNow + 60s).doubt, "");
  EXPECT_NE(check(ask("lead", first), kNow + 1h).doubt, "");
}

TEST_F(ProofsTest, AProofIsHeardOnceAlsoWhenItsChallengeIsTheOlderOne) {
  const Asked asked = ask("lead", newest());
  EXPECT_EQ(check(asked).heard(), "lead");
  EXPECT_EQ(check(asked).heard(), "");
  EXPECT_NE(newest(kNow + 31s), asked.header.challenge());
  const Verdict again = check(asked, kNow + 31s);
  EXPECT_EQ(again.doubt, "");
  EXPECT_FALSE(again.is_first);
}
}  // namespace
