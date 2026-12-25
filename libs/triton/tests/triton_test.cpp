#include <google/protobuf/descriptor.h>
#include <gtest/gtest.h>

#include <cctype>
#include <set>
#include <string>

#include "poseidon/triton/v1/triton.pb.h"

namespace {
namespace msg = poseidon::triton::v1;
using google::protobuf::Descriptor;
using google::protobuf::FileDescriptor;

TEST(Triton, EveryRequestHasItsLabelItsHeaderAndItsReply) {
  const FileDescriptor& file = *msg::RequestHeader::descriptor()->file();
  std::set<std::string> keys;
  for (int index = 0; index < file.message_type_count(); ++index) {
    const Descriptor& message = *file.message_type(index);
    const std::string& name = message.name();
    const bool request = name.ends_with("Request");
    if (!request && !name.ends_with("Reply")) {
      continue;
    }
    const auto* header = message.FindFieldByNumber(1);
    ASSERT_NE(header, nullptr) << name;
    EXPECT_EQ(header->name(), "header") << name;
    ASSERT_NE(header->message_type(), nullptr) << name;
    EXPECT_EQ(header->message_type()->name(), request ? "RequestHeader" : "ReplyHeader") << name;
    const std::string stem = name.substr(0, name.size() - (request ? 7 : 5));
    EXPECT_NE(file.FindMessageTypeByName(stem + (request ? "Reply" : "Request")), nullptr) << name;
    if (request) {
      const msg::Operation& label = message.options().GetExtension(msg::operation);
      EXPECT_NE(label.key(), "") << name;
      EXPECT_FALSE((label.key() + "/").starts_with("team/")) << name << ": kept for shared values";
      EXPECT_FALSE(label.key().contains('*')) << name << ": would take the keys of others";
      EXPECT_GT(label.request_max(), 0) << name;
      EXPECT_GE(label.reply_max(), 256) << name << ": too small for a refusal in words";
      EXPECT_TRUE(keys.insert(label.key()).second) << name << ": two operations on one key";
    }
  }
  EXPECT_FALSE(keys.empty());
}

TEST(Triton, EnumValuesCarryTheirEnumsNameAndOnlyResultCodeGivesZeroAMeaning) {
  const FileDescriptor& file = *msg::RequestHeader::descriptor()->file();
  for (int index = 0; index < file.enum_type_count(); ++index) {
    const google::protobuf::EnumDescriptor& type = *file.enum_type(index);
    std::string prefix;  // NodeKind: NODE_KIND_
    for (const char letter : type.name()) {
      prefix += std::string(!prefix.empty() && std::isupper(letter) != 0 ? "_" : "");
      prefix += static_cast<char>(std::toupper(letter));
    }
    for (int value = 0; value < type.value_count(); ++value) {
      EXPECT_TRUE(type.value(value)->name().starts_with(prefix + "_")) << type.value(value)->name();
    }
    EXPECT_EQ(type.value(0)->number(), 0) << type.name();
    EXPECT_EQ(type.value(0)->name(), prefix + (prefix == "RESULT_CODE" ? "_OK" : "_UNSPECIFIED"));
  }
}

TEST(Triton, NoMessageHoldsATypeOfItsOwnOrAMapWhichTheRecordWouldMiss) {
  const FileDescriptor& file = *msg::RequestHeader::descriptor()->file();
  for (int index = 0; index < file.message_type_count(); ++index) {
    const Descriptor& message = *file.message_type(index);
    EXPECT_EQ(message.nested_type_count(), 0) << message.name();
    EXPECT_EQ(message.enum_type_count(), 0) << message.name();
  }
}

TEST(Triton, TheSummaryStaysSmall) {
  const Descriptor& summary = *msg::Summary::descriptor();
  for (int index = 0; index < summary.field_count(); ++index) {
    EXPECT_LT(summary.field(index)->number(), 16) << summary.field(index)->name();
    EXPECT_EQ(summary.field(index)->message_type(), nullptr);
  }
  msg::Summary idle;
  idle.set_boot(1765785600);
  idle.set_state(msg::MISSION_STATE_IDLE);
  EXPECT_LT(idle.ByteSizeLong(), 20);
}

TEST(Triton, AStopIsAFewBytes) {
  msg::StopMissionRequest stop;
  stop.mutable_header()->set_principal("station-1");
  stop.mutable_header()->set_request_id(std::string(16, 'r'));
  EXPECT_EQ(stop.ByteSizeLong(), 31);
  msg::StopMissionRequest read;
  ASSERT_TRUE(read.ParseFromString(stop.SerializeAsString()));
  EXPECT_EQ(read.header().request_id(), stop.header().request_id());
}
}  // namespace
