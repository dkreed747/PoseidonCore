#include "poseidon/core/restart_record.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {
using namespace poseidon;
using namespace std::chrono_literals;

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
  record.keep({.phase = Phase::Mission, .name = "survey the bay"}, 0);
  record.settle(1min);
  EXPECT_EQ(text(), "0 survey the bay\n");
  record.keep({.phase = Phase::Recovery, .name = "survey the bay", .restarts = 2}, 0);
  record.settle(1min);
  EXPECT_EQ(found().name, "survey the bay");
  EXPECT_EQ(found().restarts, 2);
  record.keep({}, 0);
  record.settle(1min);
  EXPECT_FALSE(std::filesystem::exists(file));
  EXPECT_FALSE(record.take_failure());
}

TEST_F(RestartRecordTest, WritesWhatWasKeptLastBeforeItEnds) {
  {
    RestartRecord record{file};
    for (int restarts = 0; restarts <= RestartRecord::kMostRestarts; ++restarts) {
      record.keep({.phase = Phase::Recovery, .name = "route", .restarts = restarts}, 0);
    }
  }
  EXPECT_EQ(found().restarts, RestartRecord::kMostRestarts);
}

// A crash loop with minutes between its restarts still runs out of them.
TEST_F(RestartRecordTest, CountsFromZeroOnceTheCoreHasBeenUpForAnHour) {
  const Mission third{.phase = Phase::Recovery, .name = "hold", .restarts = 3};
  RestartRecord record{file};
  record.keep(third, 3600);
  record.settle(1min);
  EXPECT_EQ(text(), "3 hold\n");
  record.keep(third, 3600.1);
  record.settle(1min);
  EXPECT_EQ(text(), "0 hold\n");
}

// However long an idle Core is up, one more restart must not fly the fallback tree.
TEST_F(RestartRecordTest, SaysThatARestartLeftTheCoreIdleForAsLongAsItIsUp) {
  const Mission idle{.name = "hold", .restarts = RestartRecord::kLeftIdle};
  RestartRecord record{file};
  record.keep(idle, 3600.1);
  record.settle(1min);
  EXPECT_EQ(found(), idle);
}

// Something was flying, whatever the file says. A count the Core never writes is no count.
TEST_F(RestartRecordTest, TakesADamagedFileForAnUnknownMission) {
  for (const char* damaged : {"", "route", "2", "-1 route", "5 route", "99999999999 route"}) {
    std::ofstream{file} << damaged;
    EXPECT_EQ(found(), Mission{.name = "unknown"}) << damaged;
  }
}

TEST_F(RestartRecordTest, SaysOnceThatItCannotWrite) {
  RestartRecord record{file};
  std::filesystem::remove_all(folder);
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  EXPECT_TRUE(record.take_failure());
  EXPECT_FALSE(record.take_failure());
}

}  // namespace
