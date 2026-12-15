#include <google/protobuf/descriptor.h>
#include <gtest/gtest.h>

#include <string>

#include "poseidon/triton/v1/triton.pb.h"

namespace {
namespace msg = poseidon::triton::v1;
using google::protobuf::Descriptor;
using google::protobuf::FileDescriptor;

// The rules every later addition must keep, checked over the whole file.
TEST(Triton, EveryRequestAndReplyStartsWithItsHeader) {
  const FileDescriptor& file = *msg::RequestHeader::descriptor()->file();
  int operations = 0;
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
    // Every request has its reply, so a client can always be told what happened.
    const std::string stem = name.substr(0, name.size() - (request ? 7 : 5));
    EXPECT_NE(file.FindMessageTypeByName(stem + (request ? "Reply" : "Request")), nullptr) << name;
    operations += request ? 1 : 0;
  }
  EXPECT_EQ(operations, 6);
}

TEST(Triton, OnlyResultCodeGivesZeroAMeaning) {
  const FileDescriptor& file = *msg::RequestHeader::descriptor()->file();
  for (int index = 0; index < file.enum_type_count(); ++index) {
    const std::string& zero = file.enum_type(index)->value(0)->name();
    EXPECT_TRUE(zero == "OK" || zero.ends_with("_UNSPECIFIED")) << zero;
  }
  EXPECT_EQ(msg::Summary::descriptor()->field_count(), 8);  // every tag one byte
  EXPECT_EQ(msg::RequestHeader{}.ByteSizeLong(), 0);
}

TEST(Triton, AStopIsAFewBytes) {
  msg::StopMissionRequest stop;
  stop.mutable_header()->set_client_id(std::string(16, 'c'));
  stop.mutable_header()->set_request_id(std::string(16, 'r'));
  EXPECT_EQ(stop.ByteSizeLong(), 38);  // what the interface document promises a weak link
  msg::StopMissionRequest read;
  ASSERT_TRUE(read.ParseFromString(stop.SerializeAsString()));
  EXPECT_EQ(read.header().request_id(), stop.header().request_id());
}
}  // namespace
