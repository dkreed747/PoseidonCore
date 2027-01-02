#include "poseidon/triton/proof.hpp"

#include <gtest/gtest.h>

#include <string>

#include "poseidon/triton/v1/triton.pb.h"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::triton::is_proven;
using poseidon::triton::key_from;
using poseidon::triton::proven;
using poseidon::triton::public_key;

const std::string kStart = "poseidon/0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41/v1/execution/start";
const std::string kSecret =
    *key_from("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
const std::string kPublic = public_key(kSecret);

TEST(Proof, IsReadAsAFieldOfTheHeader) {
  msg::StartMissionRequest request;
  request.mutable_header()->set_principal("lead");
  request.set_library_id(5);
  const std::string sent = proven(kStart, request.SerializeAsString(), kSecret);
  msg::StartMissionRequest read;
  ASSERT_TRUE(read.ParseFromString(sent));
  EXPECT_EQ(read.header().principal(), "lead");
  EXPECT_EQ(read.header().proof(), sent.substr(sent.size() - 64));
  EXPECT_EQ(read.library_id(), 5);
  EXPECT_TRUE(is_proven(kStart, sent, kPublic));
}

TEST(Proof, HoldsForOneKeyOneSecretAndEveryByte) {
  const std::string sent = proven(kStart, "any request", kSecret);
  EXPECT_FALSE(is_proven("poseidon/another/v1/execution/start", sent, kPublic));
  EXPECT_FALSE(is_proven(kStart, sent, public_key(std::string(32, 't'))));
  for (std::size_t i = 0; i < sent.size(); ++i) {
    std::string changed = sent;
    changed[i] = static_cast<char>(changed[i] ^ 1);
    EXPECT_FALSE(is_proven(kStart, changed, kPublic)) << i;
  }
  EXPECT_FALSE(is_proven(kStart, sent.substr(1), kPublic));
  EXPECT_FALSE(is_proven(kStart, "", kPublic));
}

TEST(Proof, AKeyIs64HexDigits) {
  EXPECT_TRUE(key_from("ABCDEF0101010101010101010101010101010101010101010101010101010101"));
  EXPECT_FALSE(key_from("abcdef010101010101010101010101010101010101010101010101010101010"));
  EXPECT_FALSE(key_from("-1cdef0101010101010101010101010101010101010101010101010101010101"));
  EXPECT_FALSE(key_from("0xcdef0101010101010101010101010101010101010101010101010101010101"));
  EXPECT_FALSE(key_from(""));
  EXPECT_FALSE(key_from(std::string(64, '0')));
  const std::string secret = "secret-" + std::string(64, 'a');
  EXPECT_TRUE(poseidon::triton::secret_from(secret));
  EXPECT_FALSE(key_from(secret));
  EXPECT_FALSE(poseidon::triton::secret_from(std::string(64, 'a')));
}
}  // namespace
