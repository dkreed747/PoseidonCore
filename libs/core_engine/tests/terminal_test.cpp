#include "poseidon/core/engine/terminal.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>

namespace {
using poseidon::ControlsEscaped;

TEST(ControlsEscaped, LeavesOnlyLineBreaksAndTabs) {
  std::ostringstream out;
  {
    const ControlsEscaped filter{out};
    out << "a\tb\n" << '\x1b' << "[2J\r\x7f " << std::string{"\xc2\x9b"} << " \u00b0 \u00db";
  }
  EXPECT_EQ(out.str(), "a\tb\n\\x1b[2J\\x0d\\x7f \\x9b \u00b0 \u00db");
  out.str("");
  out << '\x1b';
  EXPECT_EQ(out.str(), "\x1b");
}
}  // namespace
