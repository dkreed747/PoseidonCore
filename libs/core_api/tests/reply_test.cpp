#include "poseidon/core/api/reply.hpp"

#include <google/protobuf/descriptor.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/engine/tree.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::api::kHeaderMax;

std::string sender_in(const std::string& start) {
  return poseidon::api::header_in(std::vector<std::uint8_t>{start.begin(), start.end()})
      .principal();
}

std::string sent_by(const std::string& name) {
  msg::EditTreeRequest request;
  request.mutable_header()->set_principal(name);
  request.mutable_header()->set_request_id(std::string(16, 'r'));
  return request.SerializeAsString();
}

TEST(Sender, IsReadFromTheFirstBytesOfARequest) {
  const std::string longest(64, 'a');
  EXPECT_EQ(sender_in(sent_by("station-1")), "station-1");
  EXPECT_EQ(sender_in((sent_by(longest) + std::string(1000, '\xff')).substr(0, kHeaderMax)),
            longest);
}

TEST(Sender, IsNobodyWithoutAHeaderInFront) {
  msg::EditTreeRequest late;
  late.set_library_id(1);
  const std::string whole = sent_by("station-1");
  for (const std::string& start :
       {std::string{}, std::string{"\xff\xff"}, late.SerializeAsString() + whole,
        whole.substr(0, whole.size() - 1), sent_by(std::string(300, 'a')).substr(0, kHeaderMax)}) {
    EXPECT_EQ(sender_in(start), "");
  }
}

struct Answered {
  std::size_t size;
  msg::ReplyHeader header;
};

Answered answered(const google::protobuf::Message& reply, const msg::Operation& operation) {
  const std::string bytes = poseidon::api::bytes_within_limit(reply, operation);
  const std::unique_ptr<google::protobuf::Message> read{reply.New()};
  EXPECT_TRUE(read->ParseFromString(bytes));
  const auto* header = read->GetDescriptor()->FindFieldByNumber(1);
  return {.size = bytes.size(),
          .header = dynamic_cast<const msg::ReplyHeader&>(
              read->GetReflection()->GetMessage(*read, header))};
}

std::unique_ptr<google::protobuf::Message> reply_with(const google::protobuf::Descriptor& type,
                                                      msg::ResultCode code,
                                                      const std::string& message) {
  std::unique_ptr<google::protobuf::Message> reply{
      google::protobuf::MessageFactory::generated_factory()->GetPrototype(&type)->New()};
  auto& header = dynamic_cast<msg::ReplyHeader&>(
      *reply->GetReflection()->MutableMessage(reply.get(), type.FindFieldByNumber(1)));
  header.set_code(code);
  header.set_message(message);
  return reply;
}

TEST(Limit, HoldsForEveryOperation) {
  const auto& file = *msg::Operation::descriptor()->file();
  int operations = 0;
  for (int index = 0; index < file.message_type_count(); ++index) {
    const auto& request = *file.message_type(index);
    if (!request.options().HasExtension(msg::operation)) {
      continue;
    }
    ++operations;
    const msg::Operation& operation = request.options().GetExtension(msg::operation);
    SCOPED_TRACE(operation.key());
    const std::string stem = request.name().substr(0, request.name().size() - 7);
    const auto& type = *file.FindMessageTypeByName(stem + "Reply");
    const std::size_t most = operation.reply_max();

    std::string lines;
    const std::size_t width = std::max<std::size_t>(9, most / 2000);
    const std::size_t written = (most / width) + 1;
    for (std::size_t line = 0; line < written; ++line) {
      lines += std::format("{:0{}}\n", line, width);
    }
    const Answered refused =
        answered(*reply_with(type, msg::RESULT_CODE_VALIDATION_FAILED, lines), operation);
    EXPECT_LE(refused.size, most);
    EXPECT_GT(refused.size + width + 64, most);
    EXPECT_EQ(refused.header.code(), msg::RESULT_CODE_VALIDATION_FAILED);
    const std::string& message = refused.header.message();
    const auto kept = std::ranges::count(message, '\n') - 1;
    EXPECT_TRUE(message.ends_with(std::format("{:0{}}\nand {} more\n", kept - 1, width,
                                              static_cast<std::int64_t>(written) - kept)));

    const Answered whole = answered(*reply_with(type, msg::RESULT_CODE_OK, lines), operation);
    EXPECT_LE(whole.size, most);
    EXPECT_EQ(whole.header.code(), msg::RESULT_CODE_UNSUPPORTED);
    EXPECT_TRUE(whole.header.message().ends_with(
        std::format(" bytes, and {} sends at most {}", operation.key(), most)))
        << whole.header.message();
  }
  EXPECT_GT(operations, 0);
}

TEST(Refusal, IsReadableWhateverItQuotes) {
  for (const auto& [text, shown] :
       std::vector<std::pair<std::string, std::string>>{{"no leg", "no leg"},
                                                        {"Zo\u00eb", "Zo\u00eb"},
                                                        {"Zo\xeb", "Zo?"},
                                                        {"Zo\u00eb \xff", "Zo?? ?"}}) {
    msg::StopMissionReply reply;
    poseidon::api::refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, text);
    EXPECT_EQ(answered(reply, msg::StopMissionRequest::descriptor()->options().GetExtension(
                                  msg::operation))
                  .header.message(),
              shown);
  }
}

TEST(Limit, LeavesAReplyThatFitsAsItIs) {
  msg::Operation operation;
  msg::StopMissionReply reply;
  reply.mutable_header()->set_code(msg::RESULT_CODE_INTERNAL);
  reply.mutable_header()->set_message(std::string(300, 'a'));
  operation.set_reply_max(reply.ByteSizeLong());
  EXPECT_EQ(poseidon::api::bytes_within_limit(reply, operation), reply.SerializeAsString());
  operation.set_reply_max(reply.ByteSizeLong() - 1);
  EXPECT_LE(answered(reply, operation).size, operation.reply_max());
}

TEST(Limit, CutsALineThatIsTooLongBetweenTwoCharacters) {
  msg::Operation operation;
  for (const std::uint32_t most : {256, 257, 258}) {
    operation.set_reply_max(most);
    msg::EditTreeReply reply;
    reply.mutable_header()->set_code(msg::RESULT_CODE_INVALID_ARGUMENT);
    std::string line;
    for (int count = 0; count < 200; ++count) {
      line += "\u20ac";
    }
    reply.mutable_header()->set_message(line);
    const Answered cut = answered(reply, operation);
    EXPECT_LE(cut.size, most);
    const std::string& message = cut.header.message();
    const std::size_t kept = message.find("...");
    EXPECT_EQ(kept % 3, 0);
    EXPECT_EQ(message.substr(kept), std::format("... and {} more bytes\n", 600 - kept));
  }
}

TEST(Limit, KeepsTheRefusalWhereTheRestOfTheReplyIsTooLarge) {
  msg::Operation operation;
  operation.set_reply_max(256);
  msg::DeleteTreeReply reply;
  reply.mutable_header()->set_code(msg::RESULT_CODE_INTERNAL);
  reply.mutable_header()->set_message("the disk failed");
  reply.add_deleted()->set_name(std::string(300, 'a'));
  const Answered kept = answered(reply, operation);
  EXPECT_LE(kept.size, 256);
  EXPECT_EQ(kept.header.code(), msg::RESULT_CODE_INTERNAL);
  EXPECT_EQ(kept.header.message(), "the disk failed");
}

TEST(Limit, HasRoomForAllThatOneEditCanInsert) {
  const auto& operation =
      msg::EditTreeRequest::descriptor()->options().GetExtension(msg::operation);
  msg::EditTreeReply reply;
  for (std::size_t node = 0; node < poseidon::kMaxNodes; ++node) {
    reply.add_assigned(std::to_string(std::uint64_t{poseidon::kMaxId} + node));
  }
  EXPECT_EQ(poseidon::api::bytes_within_limit(reply, operation), reply.SerializeAsString());
}
}  // namespace
