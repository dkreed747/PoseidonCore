#include "poseidon/core/api/replies.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

namespace {
using poseidon::api::Replies;

TEST(Replies, KeepsTheNewestByCount) {
  Replies replies;
  for (std::size_t count = 0; count <= Replies::kMaxCount; ++count) {
    replies.keep(std::to_string(count), "reply " + std::to_string(count));
  }
  EXPECT_EQ(replies.find("0"), nullptr);
  ASSERT_NE(replies.find("1"), nullptr);
  EXPECT_EQ(*replies.find("1"), "reply 1");
  EXPECT_EQ(replies.find("never asked"), nullptr);
}

TEST(Replies, KeepsTheNewestBySizeAndTheLastWhateverItsSize) {
  Replies replies;
  const std::string third(Replies::kMaxBytes / 3, 'x');
  for (const char* asked : {"a", "b", "c"}) {
    replies.keep(asked, third);
  }
  EXPECT_EQ(replies.find("a"), nullptr);  // three thirds and what names them are over the limit
  EXPECT_NE(replies.find("b"), nullptr);
  replies.keep("large", std::string(2 * Replies::kMaxBytes, 'x'));
  EXPECT_EQ(replies.find("c"), nullptr);
  EXPECT_NE(replies.find("large"), nullptr);
  replies.keep("small", "x");
  EXPECT_EQ(replies.find("large"), nullptr);
  EXPECT_NE(replies.find("small"), nullptr);
}
}  // namespace
