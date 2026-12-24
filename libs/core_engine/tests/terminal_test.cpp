#include "poseidon/core/engine/terminal.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <thread>

namespace {
using poseidon::EscapedLines;

TEST(EscapedLines, LeavesOnlyLineBreaksAndTabs) {
  std::ostringstream out;
  {
    const EscapedLines filter{out};
    out << "a\tb\n" << '\x1b' << "[2J\r\x7f " << std::string{"\xc2\x9b"} << " \u00b0 \u00db";
  }
  EXPECT_EQ(out.str(), "a\tb\n\\x1b[2J\\x0d\\x7f \\x9b \u00b0 \u00db");
  out.str("");
  out << '\x1b';
  EXPECT_EQ(out.str(), "\x1b");
}

TEST(EscapedLines, KeepsTheLinesOfTwoThreadsApartOnTwoStreamsOfOneLog) {
  std::stringbuf log;
  std::ostream out{&log};
  std::ostream err{&log};
  err.tie(&out);
  err << std::unitbuf;
  const EscapedLines whole_out{out};
  const EscapedLines whole_err{err};
  out << "node 0\nserving " << 1;
  std::thread{[&] {
    err << "link " << 2 << '\n';
    out << "node " << 3 << '\n';
  }}.join();
  out << "/v1\n";
  EXPECT_EQ(log.str(), "node 0\nlink 2\nnode 3\nserving 1/v1\n");
}
}  // namespace
