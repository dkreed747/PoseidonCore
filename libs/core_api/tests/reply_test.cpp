#include "poseidon/core/api/reply.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::api::kHeaderMax;

std::string sender_in(const std::string& start) {
  return poseidon::api::sender_in(std::vector<std::uint8_t>{start.begin(), start.end()});
}

std::string sent_by(const std::string& name) {
  msg::EditTreeRequest request;
  request.mutable_header()->set_principal(name);
  request.mutable_header()->set_request_id(std::string(16, 'r'));
  return request.SerializeAsString();
}

// What comes after the header is not read, so it may be anything and any amount.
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
}  // namespace
