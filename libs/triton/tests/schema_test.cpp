#include "poseidon/triton/schema.hpp"

#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/text_format.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <string>

namespace {
namespace pb = google::protobuf;

std::uint64_t hash_of(const std::string& text) {
  pb::FileDescriptorProto file;
  pb::DescriptorPool pool;
  const pb::FileDescriptor* schema =
      pb::TextFormat::ParseFromString("name: 'example.proto' syntax: 'proto3' " + text, &file)
          ? pool.BuildFile(file)
          : nullptr;
  if (schema == nullptr) {
    throw std::invalid_argument(text);
  }
  return poseidon::triton::schema_hash(*schema);
}

std::string point(const std::string& field, const std::string& more = "") {
  return "message_type { name: 'Point' field { label: LABEL_OPTIONAL " + field + " } " + more +
         " }";
}

TEST(SchemaHash, ChangesWithTheSchemaAndNotWithAComment) {
  const std::string field = "name: 'x' number: 1 type: TYPE_INT32";
  const std::uint64_t hash = hash_of(point(field));
  EXPECT_EQ(hash_of(point(field) + "source_code_info { location { path: [ 4, 0 ] span: [ 3, 0, 9 ] "
                                   "leading_comments: 'Where.' } }"),
            hash);
  for (const std::string& changed : {
           point("name: 'x' number: 2 type: TYPE_INT32"),
           point("name: 'x' number: 1 type: TYPE_INT64"),
           point("name: 'east' number: 1 type: TYPE_INT32"),
           point(field, "field { name: 'y' number: 2 type: TYPE_INT32 label: LABEL_OPTIONAL }"),
           point(field, "reserved_range { start: 2 end: 3 }"),
           point(field, "options { deprecated: true }"),
           point(field) + "enum_type { name: 'Kind' value { name: 'KIND_UNSPECIFIED' number: 0 } }",
       }) {
    EXPECT_NE(hash_of(changed), hash) << changed;
  }
}
}  // namespace
