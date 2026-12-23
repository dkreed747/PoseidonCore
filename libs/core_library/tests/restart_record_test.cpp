#include "poseidon/core/restart_record.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <thread>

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
  EXPECT_FALSE(record.failing());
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

// Something was flying, whatever the file says. A count the Core never writes is no count.
TEST_F(RestartRecordTest, TakesADamagedFileForAnUnknownMission) {
  for (const char* damaged : {"", "route", "2", "-1 route", "4 route", "99999999999 route"}) {
    std::ofstream{file} << damaged;
    EXPECT_EQ(found(), Mission{.name = "unknown"}) << damaged;
  }
}

// A mission with edits is on the disk from before the record names it until it names another.
struct EditedRecordTest : RestartRecordTest {
  static Store::Kept edited(char hash) {
    return {.revision = {.name = "route", .hash = std::string(32, hash)}, .text = "a", .over = {}};
  }
  static Mission flying(char hash) {
    return {.phase = Phase::Mission, .name = edited(hash).revision.key()};
  }
  // The first byte of each hash in the store, once those are the `wanted`, or at last.
  [[nodiscard]] std::set<char> kept(const std::set<char>& wanted) const {
    std::set<char> hashes;
    for (int tries = 0; tries < 500; ++tries) {
      hashes.clear();
      for (const Store::Kept& one : edits.read()) {
        hashes.insert(one.revision.hash.front());
      }
      if (hashes == wanted) {
        break;
      }
      std::this_thread::sleep_for(10ms);
    }
    return hashes;
  }
  FolderStore edits{folder / "unsaved"};
};

TEST_F(EditedRecordTest, KeepsTheOneBeforeUntilTheRecordNamesTheNext) {
  RestartRecord record{file, &edits};
  EXPECT_EQ(record.keep_edited(edited('a'), 1min), "");
  record.keep(flying('a'), 0);
  record.settle(1min);
  EXPECT_EQ(record.keep_edited(edited('b'), 1min), "");
  EXPECT_EQ(kept({'a', 'b'}), (std::set{'a', 'b'}));  // a crash here still finds the first
  record.keep(flying('b'), 0);
  EXPECT_EQ(kept({'b'}), std::set{'b'});
  record.keep({}, 0);
  EXPECT_EQ(kept({}), std::set<char>{});
}

// A stop can be written between the two. What is about to fly must outlive it.
TEST_F(EditedRecordTest, AStopLeavesTheOneThatIsAboutToFly) {
  RestartRecord record{file, &edits};
  EXPECT_EQ(record.keep_edited(edited('a'), 1min), "");
  record.keep(flying('a'), 0);
  record.settle(1min);
  EXPECT_EQ(record.keep_edited(edited('b'), 1min), "");
  record.keep({}, 0);
  EXPECT_EQ(kept({'b'}), std::set{'b'});
  record.keep(flying('b'), 0);
  record.settle(1min);
  record.keep({}, 0);
  EXPECT_EQ(kept({}), std::set<char>{});
}

TEST_F(EditedRecordTest, WhatACrashLeftStaysUntilAnotherMissionFlies) {
  {
    RestartRecord record{file, &edits};
    EXPECT_EQ(record.keep_edited(edited('a'), 1min), "");
    record.keep(flying('a'), 0);
  }
  RestartRecord record{file, &edits};
  EXPECT_EQ(record.keep_edited(edited('b'), 1min), "");
  record.keep({}, 0);  // the fallback tree has ended
  record.settle(1min);
  EXPECT_EQ(kept({'a', 'b'}), (std::set{'a', 'b'}));
  record.keep(flying('b'), 0);
  EXPECT_EQ(kept({'b'}), std::set{'b'});
}

// As on a full disk: what cannot be replaced can still be cut.
TEST_F(EditedRecordTest, ARecordThatCannotBeWrittenDoesNotNameTheMissionBeforeTheEdit) {
  RestartRecord record{file, &edits};
  record.keep(flying('a'), 0);
  record.settle(1min);
  std::filesystem::create_directory(folder / "saving.new");
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  EXPECT_TRUE(record.failing());
  EXPECT_EQ(text(), "0 route");
  EXPECT_EQ(found(), Mission{.name = "route"});
  EXPECT_NE(record.keep_edited(edited('b'), 1min), "");  // no use: the record could not name it
}

// The mission flies on, so a restart must know of it as soon as the disk works again.
TEST_F(RestartRecordTest, TriesAWriteThatFailedAgainUntilItSucceeds) {
  RestartRecord record{file};
  const std::filesystem::path in_the_way = folder / "saving.new";
  std::filesystem::create_directory(in_the_way);
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  EXPECT_TRUE(record.failing());
  std::this_thread::sleep_for(1500ms);  // it fails once more
  EXPECT_TRUE(record.failing());
  std::filesystem::remove(in_the_way);
  for (int tries = 0; tries < 1000 && record.failing(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(text(), "0 route\n");
  std::filesystem::remove(file);
  std::this_thread::sleep_for(1500ms);
  EXPECT_FALSE(std::filesystem::exists(file)) << "it goes on writing what it has written";
}

// A mission that was stopped is not interrupted, also when the Core ends before the next try.
TEST_F(RestartRecordTest, TriesOnceMoreWhenItEnds) {
  std::filesystem::create_directories(file / "in the way");
  {
    RestartRecord record{file};
    record.keep({}, 0);
    record.settle(1min);
    EXPECT_TRUE(record.failing());
    std::filesystem::remove(file / "in the way");
  }
  EXPECT_FALSE(std::filesystem::exists(file));
}

}  // namespace
