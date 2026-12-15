#include "poseidon/version.hpp"

#include <gtest/gtest.h>

#include <regex>
#include <string>

TEST(Version, IsSemVer) {
  const std::string version{poseidon::version()};
  EXPECT_TRUE(std::regex_match(version, std::regex{R"(\d+\.\d+\.\d+)"})) << version;
}
