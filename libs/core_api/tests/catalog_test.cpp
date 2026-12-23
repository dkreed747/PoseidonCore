#include "poseidon/core/api/catalog.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "poseidon/triton/schema.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

msg::GetIdentityReply identity_of(const std::string& name) {
  const Registry registry;
  const MissionLibrary library{registry, {}, nullptr};
  const api::Catalog catalog{
      registry, library, {.id = "0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41", .name = name}};
  msg::GetIdentityReply sent;
  catalog.identity({}, sent);
  msg::GetIdentityReply read;
  EXPECT_TRUE(read.ParseFromString(sent.SerializeAsString())) << name;
  return read;
}

// What a client reads as the name of a Core that was given this one.
std::string told(const std::string& name) { return identity_of(name).participant_name(); }

TEST(Catalog, TellsTheHashOfTheSchemaItServes) {
  EXPECT_EQ(identity_of("auv1").schema_hash(),
            triton::schema_hash(*msg::GetIdentityReply::descriptor()->file()));
}

TEST(Catalog, TellsAnyNameAClientCanRead) {
  for (const char* name : {"auv1", "AUV 1", "sp\u00e4htrupp", "\u6d77\u795e"}) {
    EXPECT_EQ(told(name), name);
  }
  EXPECT_EQ(told(std::string(64, 'x')), std::string(64, 'x'));
}

TEST(Catalog, RefusesANameNoClientCanReadOrPrint) {
  const std::vector<std::string> refused{
      "",
      std::string(65, 'x'),
      "sp\xe4htrupp",      // Latin-1
      "auv\xc3",           // ends inside a letter
      "\xc0\xaf",          // a '/' in two bytes
      "\xed\xa0\x80",      // half of a UTF-16 pair
      "\xf4\x90\x80\x80",  // past the last code point
      "auv1\nauv2",
      "auv\x7f",
      {"auv\0", 4},
  };
  for (const std::string& name : refused) {
    EXPECT_THROW(told(name), std::invalid_argument) << testing::PrintToString(name);
  }
}
}  // namespace
