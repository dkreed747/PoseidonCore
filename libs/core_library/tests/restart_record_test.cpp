#include "poseidon/core/restart_record.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {
using namespace poseidon;

struct RestartRecordTest : testing::Test {
  RestartRecordTest() {
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
  }
  [[nodiscard]] std::string text() const {
    std::ifstream left{file};
    return {std::istreambuf_iterator<char>{left}, {}};
  }
  // What a Core that starts now finds.
  [[nodiscard]] Mission found() const { return RestartRecord{file}.found(); }

  std::filesystem::path folder = std::filesystem::path{testing::TempDir()} /
                                 testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::path file = folder / "interrupted";
};

TEST_F(RestartRecordTest, SaysWhatFliesForAsLongAsItFlies) {
  EXPECT_EQ(found(), Mission{});
  RestartRecord record{file};
  record.keep({.phase = Phase::Mission, .name = "survey the bay"});
  record.settle();
  EXPECT_EQ(text(), "0 survey the bay\n");
  record.keep({.phase = Phase::Recovery, .name = "survey the bay", .restarts = 2});
  record.settle();
  EXPECT_EQ(found().name, "survey the bay");
  EXPECT_EQ(found().restarts, 2);
  record.keep({});
  record.settle();
  EXPECT_FALSE(std::filesystem::exists(file));
  EXPECT_FALSE(record.take_failure());
}

TEST_F(RestartRecordTest, WritesWhatWasKeptLastBeforeItEnds) {
  {
    RestartRecord record{file};
    for (int restarts = 0; restarts <= RestartRecord::kMostRestarts; ++restarts) {
      record.keep({.phase = Phase::Recovery, .name = "route", .restarts = restarts});
    }
  }
  EXPECT_EQ(found().restarts, RestartRecord::kMostRestarts);
}

// Something was flying, whatever the file says. A count the Core never writes is no count.
TEST_F(RestartRecordTest, TakesADamagedFileForAnUnknownMission) {
  for (const char* damaged : {"", "route", "2", "-1 route", "4 route", "99999999999 route"}) {
    std::ofstream{file} << damaged;
    EXPECT_EQ(found(), Mission{.name = "unknown"}) << damaged;
  }
}

TEST_F(RestartRecordTest, SaysOnceThatItCannotWrite) {
  RestartRecord record{file};
  std::filesystem::remove_all(folder);
  record.keep({.phase = Phase::Mission, .name = "route"});
  record.settle();
  EXPECT_TRUE(record.take_failure());
  EXPECT_FALSE(record.take_failure());
}

TEST_F(RestartRecordTest, KeepsNothingWithoutAFile) {
  RestartRecord record{{}};
  record.keep({.phase = Phase::Mission, .name = "route"});
  record.settle();
  EXPECT_FALSE(record.take_failure());
}

}  // namespace
