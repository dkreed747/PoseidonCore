#include "poseidon/core/api/catalog.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

#include "poseidon/core/api/reply.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

std::string told(const std::string& name) {
  const Registry registry;
  const MissionLibrary library{registry, {}, nullptr};
  const api::Catalog catalog{
      registry, library, {.id = "0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41", .name = name}};
  msg::GetIdentityReply sent;
  catalog.identity({}, sent);
  msg::GetIdentityReply read;
  EXPECT_TRUE(read.ParseFromString(sent.SerializeAsString())) << name;
  return read.participant_name();
}

TEST(Catalog, TellsAnyNameAClientCanRead) {
  for (const char* name : {"auv1", "AUV 1", "sp\u00e4htrupp", "\u6d77\u795e"}) {
    EXPECT_EQ(told(name), name);
  }
  EXPECT_EQ(told(std::string(64, 'x')), std::string(64, 'x'));
}

TEST(Catalog, RefusesANameNoClientCanReadOrPrint) {
  const std::vector<std::string> refused{
      "",         std::string(65, 'x'), "sp\xe4htrupp",     "auv\xc3",
      "\xc0\xaf", "\xed\xa0\x80",       "\xf4\x90\x80\x80", "auv1\nauv2",
      "auv\x7f",  {"auv\0", 4},
  };
  for (const std::string& name : refused) {
    EXPECT_THROW(told(name), std::invalid_argument) << testing::PrintToString(name);
  }
}

struct Say : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  In<std::string> text{this, "text", "", std::string{}};
};

TEST(Catalog, FitsItsReplyWithManyLargeInterfaces) {
  Registry registry;
  registry.add<Say>("Say", "");
  constexpr std::size_t kTrees = 256;
  constexpr std::size_t kText = 65'000;
  Library files;
  for (std::size_t tree = 0; tree < kTrees; ++tree) {
    TreeDef say;
    say.name = std::format("say{}", tree);
    say.interface = {{.name = "text",
                      .direction = Port::Direction::In,
                      .type = Type::String,
                      .description = "",
                      .fallback = Value{std::string(kText, 'x')}}};
    say.root.type = "Say";
    say.root.ports.emplace("text", Ref{"text"});
    files.emplace(say.name, say);
  }
  const MissionLibrary library{registry, files, nullptr};
  const api::Catalog catalog{
      registry, library, {.id = "0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41", .name = "auv1"}};
  msg::ListNodesReply reply;
  catalog.nodes({}, reply);
  EXPECT_EQ(reply.nodes_size(), static_cast<int>(kTrees) + 1);
  EXPECT_GT(reply.ByteSizeLong(), kTrees * kText);
  const auto& operation =
      msg::ListNodesRequest::descriptor()->options().GetExtension(msg::operation);
  EXPECT_EQ(api::bytes_within_limit(reply, operation).size(), reply.ByteSizeLong());
}
}  // namespace
