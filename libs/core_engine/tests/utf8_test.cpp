#include "poseidon/core/engine/utf8.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {
using poseidon::is_utf8;

TEST(Utf8, TakesTheFirstAndTheLastCharacterOfEachLength) {
  using namespace std::string_literals;
  for (const std::string& text :
       {""s, "\0"s, "\x7f"s, "\xc2\x80"s, "\xdf\xbf"s, "\xe0\xa0\x80"s, "\xed\x9f\xbf"s,
        "\xee\x80\x80"s, "\xef\xbf\xbf"s, "\xf0\x90\x80\x80"s, "\xf4\x8f\xbf\xbf"s}) {
    EXPECT_TRUE(is_utf8("a" + text + "b")) << testing::PrintToString(text);
  }
}

TEST(Utf8, RefusesWhatIsCutOffTooLongOrNoCharacter) {
  for (const std::string text : {"\x80", "\xff", "\xc3", "\xe2\x82", "\xf0\x9f\x9a", "\xc1\xbf",
                                 "\xe0\x9f\xbf", "\xf0\x8f\xbf\xbf", "\xed\xa0\x80", "\xed\xbf\xbf",
                                 "\xf4\x90\x80\x80", "\xf8\x88\x80\x80\x80"}) {
    EXPECT_FALSE(is_utf8(text)) << testing::PrintToString(text);
    EXPECT_FALSE(is_utf8("a" + text + "b")) << testing::PrintToString(text);
  }
}
}  // namespace
