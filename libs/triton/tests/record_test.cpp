#include <google/protobuf/descriptor.h>
#include <google/protobuf/descriptor.pb.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <fstream>
#include <functional>
#include <istream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "poseidon/triton/v1/triton.pb.h"

namespace {
namespace msg = poseidon::triton::v1;
using google::protobuf::Descriptor;
using google::protobuf::DescriptorPool;
using google::protobuf::DescriptorProto;
using google::protobuf::EnumDescriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::FileDescriptor;
using google::protobuf::FileDescriptorProto;

struct Api {
  std::set<std::string> lines;
  std::map<std::string, std::uint32_t> limits;
};

std::string type_of(const FieldDescriptor& field) {
  std::string type = field.type_name();
  if (field.message_type() != nullptr) {
    type = field.message_type()->name();
  } else if (field.enum_type() != nullptr) {
    type = field.enum_type()->name();
  }
  if (const auto* oneof = field.real_containing_oneof(); oneof != nullptr) {
    return std::format("{} in {}", type, oneof->name());
  }
  if (field.is_repeated()) {
    return "repeated " + type;
  }
  return field.has_optional_keyword() ? "optional " + type : type;
}

Api api_of(const FileDescriptor& file) {
  Api api;
  for (int index = 0; index < file.message_type_count(); ++index) {
    const Descriptor& message = *file.message_type(index);
    for (int at = 0; at < message.field_count(); ++at) {
      const FieldDescriptor& field = *message.field(at);
      api.lines.insert(std::format("{}.{} = {} {}", message.name(), field.name(), field.number(),
                                   type_of(field)));
    }
    if (message.options().HasExtension(msg::operation)) {
      const msg::Operation& operation = message.options().GetExtension(msg::operation);
      api.lines.insert(std::format("{} on {}", message.name(), operation.key()));
      api.limits[message.name() + " request_max"] = operation.request_max();
      api.limits[message.name() + " reply_max"] = operation.reply_max();
    }
  }
  for (int index = 0; index < file.enum_type_count(); ++index) {
    const EnumDescriptor& type = *file.enum_type(index);
    for (int at = 0; at < type.value_count(); ++at) {
      api.lines.insert(
          std::format("{}.{} = {}", type.name(), type.value(at)->name(), type.value(at)->number()));
    }
  }
  return api;
}

std::string text_of(const Api& api) {
  std::set<std::string> lines = api.lines;
  for (const auto& [name, limit] : api.limits) {
    lines.insert(std::format("{} {}", name, limit));
  }
  std::string text;
  for (const std::string& line : lines) {
    text += line + "\n";
  }
  return text;
}

std::vector<std::string> gone(std::istream& record, const Api& api) {
  std::vector<std::string> gone;
  std::string line;
  while (std::getline(record, line)) {
    const auto limit = api.limits.find(line.substr(0, line.rfind(' ')));
    const bool kept = limit == api.limits.end()
                          ? api.lines.contains(line)
                          : limit->second >= std::stoul(line.substr(line.rfind(' ')));
    if (!kept) {
      gone.push_back(line);
    }
  }
  return gone;
}

const FileDescriptor& triton() { return *msg::RequestHeader::descriptor()->file(); }

TEST(TritonRecord, HasNothingThatTheApiLost) {
  const Api api = api_of(triton());
  std::ofstream{"api_record.txt"} << text_of(api);
  std::ifstream record{API_RECORD};
  ASSERT_TRUE(record.is_open()) << API_RECORD;
  ASSERT_NE(record.peek(), std::ifstream::traits_type::eof()) << API_RECORD;
  EXPECT_EQ(gone(record, api), std::vector<std::string>{})
      << "is in " API_RECORD " and no longer in the API. A client that uses it breaks";
}

DescriptorProto& message(FileDescriptorProto& file, const std::string& name) {
  for (DescriptorProto& message : *file.mutable_message_type()) {
    if (message.name() == name) {
      return message;
    }
  }
  throw std::out_of_range(name);
}

std::vector<std::string> gone_after(const std::function<void(FileDescriptorProto&)>& change) {
  DescriptorPool pool;
  FileDescriptorProto options;
  FileDescriptorProto::descriptor()->file()->CopyTo(&options);
  pool.BuildFile(options);
  FileDescriptorProto changed;
  triton().CopyTo(&changed);
  change(changed);
  const FileDescriptor* file = pool.BuildFile(changed);
  if (file == nullptr) {
    throw std::invalid_argument("not a valid .proto");
  }
  std::istringstream record{text_of(api_of(triton()))};
  return gone(record, api_of(*file));
}

using Lines = std::vector<std::string>;

TEST(TritonRecord, MissesAFieldThatIsTakenAwayOrChanged) {
  const auto field = [](FileDescriptorProto& file) {
    return message(file, "ReplyHeader").mutable_field(1);
  };
  const Lines line{"ReplyHeader.message = 2 string"};
  EXPECT_EQ(
      gone_after([](auto& file) { message(file, "ReplyHeader").mutable_field()->RemoveLast(); }),
      line);
  EXPECT_EQ(gone_after([&](auto& file) { field(file)->set_number(3); }), line);
  EXPECT_EQ(gone_after([&](auto& file) { field(file)->set_name("text"); }), line);
  EXPECT_EQ(gone_after([&](auto& file) {
              field(file)->set_type(google::protobuf::FieldDescriptorProto::TYPE_BYTES);
            }),
            line);
  EXPECT_EQ(gone_after([&](auto& file) {
              field(file)->set_label(google::protobuf::FieldDescriptorProto::LABEL_REPEATED);
            }),
            line);
}

TEST(TritonRecord, MissesAnEnumValueWithAnotherName) {
  EXPECT_EQ(gone_after([](auto& file) {
              file.mutable_enum_type(0)->mutable_value(1)->set_name("RESULT_CODE_WRONG");
            }),
            Lines{"ResultCode.RESULT_CODE_INVALID_ARGUMENT = 1"});
}

TEST(TritonRecord, MissesAnOperationOnAnotherKeyOrWithASmallerLimit) {
  const auto operation = [](FileDescriptorProto& file) {
    return message(file, "GetIdentityRequest").mutable_options()->MutableExtension(msg::operation);
  };
  EXPECT_EQ(gone_after([&](auto& file) { operation(file)->set_key("identity"); }),
            Lines{"GetIdentityRequest on catalog/identity"});
  EXPECT_EQ(gone_after([&](auto& file) { operation(file)->set_request_max(255); }),
            Lines{"GetIdentityRequest request_max 256"});
  EXPECT_EQ(gone_after([&](auto& file) { operation(file)->set_reply_max(255); }),
            Lines{"GetIdentityRequest reply_max 256"});
}

TEST(TritonRecord, TakesAFieldAnEnumValueAMessageAndALargerLimitMore) {
  EXPECT_EQ(gone_after([](auto& file) {
              DescriptorProto& header = message(file, "ReplyHeader");
              auto* field = header.add_field();
              *field = header.field(1);
              field->set_name("hint");
              field->set_number(3);
              field->clear_json_name();
              auto* value = file.mutable_enum_type(0)->add_value();
              value->set_name("RESULT_CODE_LATER");
              value->set_number(99);
              file.add_message_type()->set_name("Later");
              message(file, "GetIdentityRequest")
                  .mutable_options()
                  ->MutableExtension(msg::operation)
                  ->set_request_max(512);
            }),
            Lines{});
}
}  // namespace
