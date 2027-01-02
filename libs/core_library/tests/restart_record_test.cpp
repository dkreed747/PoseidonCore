#include <gtest/gtest.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "poseidon/core/saved_state.hpp"
#include "poseidon/core/sighting.hpp"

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
    std::string line;
    std::getline(left, line);
    return line.empty() ? "" : line + "\n";
  }
  [[nodiscard]] std::string all() const {
    std::ifstream left{file};
    return {std::istreambuf_iterator<char>{left}, {}};
  }
  [[nodiscard]] std::string why_no_age() const {
    return SavedState{folder}.interrupted_seconds_ago().error_or("");
  }
  [[nodiscard]] std::uint64_t count() const {
    SavedState record{folder};
    const std::uint64_t start = record.next_start();
    record.count_start(start);
    return start;
  }
  [[nodiscard]] Mission found() const { return SavedState{folder}.interrupted(); }
  [[nodiscard]] std::string why_no_progress() const {
    return SavedState{folder}.interrupted_progress().error_or("");
  }

  std::filesystem::path folder = std::filesystem::path{testing::TempDir()} /
                                 testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::path file = folder / "interrupted";
};

TEST_F(RestartRecordTest, SaysWhatFliesForAsLongAsItFlies) {
  EXPECT_EQ(found(), Mission{});
  SavedState record{folder};
  record.keep({.phase = Phase::Mission, .name = "survey-the-bay"}, 0);
  record.settle(1min);
  EXPECT_EQ(text(), "0 survey-the-bay\n");
  record.keep({.phase = Phase::Recovery, .name = "survey-the-bay", .restarts = 2}, 0);
  record.settle(1min);
  EXPECT_EQ(found(), (Mission{.phase = Phase::Recovery, .name = "survey-the-bay", .restarts = 2}));
  record.keep({}, 0);
  record.settle(1min);
  EXPECT_FALSE(std::filesystem::exists(file));
  EXPECT_FALSE(record.behind());
}

TEST_F(RestartRecordTest, KnowsThatAMissionWantsNoFallbackTree) {
  for (const std::string& hash : {sha256("route"), std::string{}}) {
    for (const bool wants : {false, true}) {
      SavedState record{folder};
      const Mission route{
          .phase = Phase::Mission, .name = "route", .hash = hash, .wants_fallback = wants};
      record.keep(route, 0);
      record.settle(1min);
      EXPECT_EQ(found(), route) << text();
    }
  }
}

TEST_F(RestartRecordTest, NamesTheRevisionThatFlies) {
  const std::string hash = sha256("route");
  for (const Revision& revision :
       {Revision{.name = "route", .hash = hash}, Revision{.name = "route", .hash = ""}}) {
    SavedState record{folder};
    record.keep({.phase = Phase::Mission, .name = revision.name, .hash = revision.hash}, 0);
    record.settle(1min);
    EXPECT_EQ(text(), "0 " + revision.key() + "\n");
    EXPECT_EQ(found().name, revision.name);
    EXPECT_EQ(found().hash, revision.hash);
  }
}

struct EditedRecordTest : RestartRecordTest {
  EditedRecordTest() {
    for (const Phase phase : {Phase::Mission, Phase::Recovery}) {
      for (const bool wants : {true, false}) {
        flown.push_back({.phase = phase,
                         .name = "route",
                         .hash = hash,
                         .wants_fallback = wants,
                         .edits = edits});
      }
    }
  }
  [[nodiscard]] std::filesystem::path kept() const {
    return folder / "revisions" / (hex(hash) + ".yaml");
  }

  std::string edited = "tree: route, as edited";
  std::string hash = sha256(edited);
  std::shared_ptr<const Edits> edits =
      std::make_shared<const Edits>(Edits{.saved_hash = sha256("as saved"), .file = edited});
  std::vector<Mission> flown;
  std::shared_ptr<const Progress> progress = std::make_shared<const Progress>();
};

TEST_F(EditedRecordTest, NamesWhatFliesAndWhatWasEditedAndKeepsTheEditsBesideIt) {
  for (const Mission& mission : flown) {
    SavedState record{folder};
    record.keep(mission, 0, progress);
    record.settle(1min);
    EXPECT_FALSE(record.behind());
    SavedState next{folder};
    EXPECT_EQ(next.interrupted().hash, hash);
    EXPECT_EQ(next.interrupted().phase, mission.phase);
    ASSERT_NE(next.interrupted().edits, nullptr) << text();
    EXPECT_EQ(next.interrupted().edits->saved_hash, edits->saved_hash);
    EXPECT_EQ(next.interrupted_progress(), *progress);
    EXPECT_EQ(next.revision(hash), edited);
    EXPECT_TRUE(next.names().empty());
  }
  EXPECT_EQ(text(),
            std::format("0 route@{} edited {} fallback\n", hex(hash), hex(edits->saved_hash)));
}

TEST_F(EditedRecordTest, NamesNoRevisionWhileTheEditsCannotBeSavedAndThenDoes) {
  std::ofstream{folder / "revisions"} << "no folder";
  SavedState record{folder};
  record.keep(flown.front(), 0, progress);
  record.settle(1min);
  EXPECT_TRUE(record.behind());
  EXPECT_EQ(text(), std::format("0 route edited {}\n", hex(edits->saved_hash)));
  EXPECT_NE(found().edits, nullptr);
  EXPECT_EQ(why_no_progress(), "its edits could not be saved");
  std::filesystem::remove(folder / "revisions");
  for (int tries = 0; tries < 1000 && record.behind(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(found().hash, hash);
  EXPECT_TRUE(std::filesystem::exists(kept()));
}

TEST_F(EditedRecordTest, NamesTheSavedMissionOnceTheEditsAreDropped) {
  Mission idle = flown.front();
  idle.restarts = SavedState::kLeftIdle;
  Mission saved = idle;
  saved.hash = edits->saved_hash;
  saved.edits = nullptr;
  SavedState record{folder};
  const auto on_record = [&] {
    record.keep(idle, 0);
    record.settle(1min);
    return found();
  };
  EXPECT_EQ(on_record().hash, hash);
  record.drop_edits_of(sha256("another"));
  EXPECT_EQ(on_record().hash, hash);
  record.drop_edits_of(edits->saved_hash);
  EXPECT_EQ(on_record(), saved);
  EXPECT_EQ(on_record(), saved);
  idle.restarts = 0;
  EXPECT_EQ(on_record().hash, hash);
  idle.phase = Phase::Recovery;
  EXPECT_EQ(on_record().hash, hash);
  record.drop_edits_of(edits->saved_hash);
  EXPECT_EQ(on_record().hash, edits->saved_hash);
}

TEST_F(EditedRecordTest, TheRecordFromBeforeTheEditStandsUntilTheEditsAreSaved) {
  const Mission before{.phase = Phase::Mission, .name = "route", .hash = edits->saved_hash};
  SavedState record{folder};
  record.keep(before, 0, progress);
  record.settle(1min);
  std::filesystem::create_directory(folder / "revisions");
  const std::filesystem::path draft = folder / "revisions" / "saving.new";
  const std::filesystem::path gate = folder / "gate";
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  record.keep(flown.front(), 0, progress);
  EXPECT_FALSE(record.settle(100ms));
  EXPECT_EQ(found(), before);
  std::filesystem::rename(draft, gate);
  std::ofstream{draft} << edited;
  const std::fstream freed{gate};
  EXPECT_TRUE(record.settle(1min));
  EXPECT_EQ(found().hash, hash);
}

TEST_F(EditedRecordTest, ADiskTooFullForASaveStillTakesTheEditsOfWhatFlies) {
  const std::uint64_t left = std::filesystem::space(folder).available;
  SavedState record{folder, 1s, left * 2};
  EXPECT_THROW(
      record.save("route", {.over = {}, .newest_first = {{.hash = hash}}}, {{hash, edited}}),
      NotNow);
  record.keep(flown.front(), 0, progress);
  record.settle(1min);
  EXPECT_FALSE(record.behind());
  EXPECT_EQ(SavedState{folder}.revision(hash), edited);
}

TEST_F(RestartRecordTest, SaysHowFarTheMissionThatFliesHasCome) {
  const Mission route{.phase = Phase::Mission, .name = "route", .hash = sha256("route")};
  const Progress first{.arguments = {{"speed", 2.0}}, .keys = {}, .nodes = {{}, {}}};
  Progress second = first;
  second.nodes.at(1).result = Status::Success;
  SavedState record{folder};
  for (const Progress& progress : {first, second}) {
    record.keep(route, 0, std::make_shared<const Progress>(progress));
    record.settle(1min);
    const SavedState next{folder};
    EXPECT_EQ(next.interrupted(), route);
    EXPECT_EQ(next.interrupted_progress(), progress);
  }
  record.keep(route, 0);
  record.settle(1min);
  EXPECT_EQ(why_no_progress(), "no progress is on record");
}

TEST_F(RestartRecordTest, SaysWhyThereIsNoProgressToGoOnFrom) {
  EXPECT_EQ(why_no_progress(), "no mission was interrupted");
  std::ofstream{file} << "0 route\n";
  EXPECT_EQ(why_no_progress(), "its edits could not be saved");
  std::ofstream{file} << "nonsense\n";
  EXPECT_EQ(why_no_progress(), "the record is damaged");
  EXPECT_EQ(why_no_age(), "the record is damaged");
}

TEST_F(RestartRecordTest, WritesNothingWhenNothingHasChanged) {
  const Mission route{.phase = Phase::Mission, .name = "route", .hash = sha256("route")};
  const Progress progress{
      .arguments = {}, .keys = {{"left", std::numeric_limits<double>::quiet_NaN()}}, .nodes = {}};
  SavedState record{folder};
  const auto written_at = [&](double uptime) {
    std::filesystem::remove(file);
    record.keep(route, uptime, std::make_shared<const Progress>(progress));
    record.settle(1min);
    return std::filesystem::exists(file);
  };
  EXPECT_TRUE(written_at(0));
  std::this_thread::sleep_for(1100ms);
  EXPECT_FALSE(written_at(9.9));
  EXPECT_TRUE(written_at(10));
}

TEST_F(RestartRecordTest, SaysHowLongAgoTheMissionLastFlew) {
  EXPECT_EQ(why_no_age(), "the record does not say when it last flew");
  std::ofstream{file} << "0 route\n";
  EXPECT_EQ(why_no_age(), "the record does not say when it last flew");
  std::filesystem::remove(file);
  SavedState record{folder};
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  EXPECT_LE(SavedState{folder}.interrupted_seconds_ago().value_or(-1), 60);
  EXPECT_GE(SavedState{folder}.interrupted_seconds_ago().value_or(-1), 0);

  Sighting earlier = Sighting::now();
  earlier.seconds_since_boot -= 1000;
  std::ofstream{file} << "0 route\n" << earlier.text() << "\n";
  const SavedState slow_to_ask{folder};
  std::this_thread::sleep_for(1100ms);
  EXPECT_GE(slow_to_ask.interrupted_seconds_ago().value_or(0), 1001);
}

TEST_F(RestartRecordTest, NotesEveryTenSecondsThatTheSameStillFlies) {
  const Mission route{.phase = Phase::Mission, .name = "route"};
  SavedState record{folder};
  const auto written_at = [&](const Mission& mission, double uptime) {
    std::filesystem::remove(file);
    record.keep(mission, uptime);
    record.settle(1min);
    return std::filesystem::exists(file);
  };
  EXPECT_TRUE(written_at(route, 0));
  std::this_thread::sleep_for(1100ms);
  EXPECT_FALSE(written_at(route, 9.9));
  EXPECT_TRUE(written_at(route, 10));
  EXPECT_TRUE(all().contains("\nseen ")) << all();
  std::this_thread::sleep_for(1100ms);
  EXPECT_FALSE(written_at(route, 19.9));
  EXPECT_TRUE(written_at(route, 20));
  const Mission idle{.phase = Phase::Mission, .name = "route", .restarts = SavedState::kLeftIdle};
  EXPECT_TRUE(written_at(idle, 21));
  std::this_thread::sleep_for(1100ms);
  EXPECT_FALSE(written_at(idle, 100));
  EXPECT_FALSE(written_at({}, 101));
  EXPECT_FALSE(written_at({}, 200));
}

TEST_F(RestartRecordTest, WritesTheSameAgainAfterAWriteThatFailed) {
  SavedState record{folder};
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  std::filesystem::remove(file);
  std::filesystem::create_directories(file / "in the way");
  record.keep({.phase = Phase::Mission, .name = "hold"}, 0);
  record.settle(1min);
  EXPECT_TRUE(record.behind());
  std::filesystem::remove_all(file);
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  EXPECT_EQ(text(), "0 route\n");
}

TEST_F(RestartRecordTest, WritesWhatWasKeptLastBeforeItEnds) {
  {
    SavedState record{folder};
    for (int restarts = 0; restarts <= SavedState::kMostRestarts; ++restarts) {
      record.keep({.phase = Phase::Recovery, .name = "route", .restarts = restarts}, 0);
    }
  }
  EXPECT_EQ(found().restarts, SavedState::kMostRestarts);
}

TEST_F(RestartRecordTest, CountsFromZeroOnceTheCoreHasBeenUpForAnHour) {
  const Mission third{.phase = Phase::Recovery, .name = "hold", .restarts = 3};
  SavedState record{folder};
  record.keep(third, 3600);
  record.settle(1min);
  EXPECT_EQ(text(), "3 hold fallback\n");
  record.keep(third, 3600.1);
  record.settle(1min);
  EXPECT_EQ(text(), "0 hold fallback\n");
}

TEST_F(RestartRecordTest, KeepsThatARestartLeftTheCoreIdleHoweverLongItIsUp) {
  const Mission idle{.phase = Phase::Mission, .name = "hold", .restarts = SavedState::kLeftIdle};
  SavedState record{folder};
  record.keep(idle, 3600.1);
  record.settle(1min);
  EXPECT_EQ(found(), idle);
}

TEST_F(RestartRecordTest, TakesADamagedFileForAnUnknownMission) {
  const std::string digits(63, 'a');
  for (const std::string& damaged :
       {std::string{}, std::string{"route"}, std::string{"2"}, std::string{"-1 route"},
        std::string{"5 route"}, std::string{"99999999999 route"}, std::string{"0 route@"},
        "0 @" + digits + "a", "0 route@" + digits, "0 route@" + digits + "A",
        "0 route@" + digits + "aa", std::string{"0 survey the bay"},
        "0 route@" + digits + "a edited", std::format("0 route@{0}a edited {0}", digits)}) {
    std::ofstream{file} << damaged;
    EXPECT_EQ(found(), (Mission{.phase = Phase::Mission, .name = "unknown"})) << damaged;
    SavedState{folder}.keep({}, 0);
    EXPECT_FALSE(std::filesystem::exists(file)) << damaged;
  }
}

TEST_F(RestartRecordTest, TriesAWriteThatFailedAgainUntilItSucceeds) {
  SavedState record{folder};
  const std::filesystem::path in_the_way = folder / "saving.new";
  std::filesystem::create_directory(in_the_way);
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  record.settle(1min);
  EXPECT_TRUE(record.behind());
  std::this_thread::sleep_for(1500ms);
  EXPECT_TRUE(record.behind());
  std::filesystem::remove(in_the_way);
  for (int tries = 0; tries < 1000 && record.behind(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(text(), "0 route\n");
  std::filesystem::remove(file);
  std::this_thread::sleep_for(1500ms);
  EXPECT_FALSE(std::filesystem::exists(file)) << "it goes on writing what it has written";
}

TEST_F(RestartRecordTest, CountsTheStartsOfACoreThatAsksForIt) {
  {
    const SavedState quiet{folder};
  }
  EXPECT_FALSE(std::filesystem::exists(folder / "starts"));
  for (const std::uint64_t start : {1, 2, 3}) {
    EXPECT_EQ(count(), start);
  }
  for (const std::string damaged : {"", "many"}) {
    std::ofstream{folder / "starts"} << damaged;
    EXPECT_EQ(count(), 1);
    EXPECT_EQ(count(), 2);
  }
}

TEST_F(RestartRecordTest, ADiskThatRefusesTheCountOfStartsHoldsNothingUp) {
  std::filesystem::create_directory(folder / "starts");
  SavedState record{folder};
  record.count_start(record.next_start());
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  EXPECT_TRUE(record.settle(1min));
  EXPECT_EQ(text(), "0 route\n");
  for (int tries = 0; tries < 1000 && !record.behind(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_TRUE(record.behind());
  std::filesystem::remove(folder / "starts");
  for (int tries = 0; tries < 1000 && record.behind(); ++tries) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_FALSE(record.behind());
  EXPECT_EQ(count(), 2);
}

TEST_F(RestartRecordTest, WhatFliesWaitsForACountThatHangsAndIsThenWritten) {
  const std::filesystem::path draft = folder / "saving.new";
  const std::filesystem::path gate = folder / "gate";
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  SavedState record{folder};
  record.count_start(7);
  std::this_thread::sleep_for(50ms);
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  EXPECT_FALSE(record.settle(100ms));
  EXPECT_TRUE(record.behind());
  std::filesystem::rename(draft, gate);
  const std::fstream freed{gate};
  EXPECT_TRUE(record.settle(1min));
}

TEST_F(RestartRecordTest, IsUpToDateAgainWhileWhatFliesKeepsChanging) {
  const std::filesystem::path draft = folder / "saving.new";
  const std::filesystem::path gate = folder / "gate";
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  SavedState record{folder};
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  EXPECT_FALSE(record.settle(50ms));
  std::filesystem::rename(draft, gate);
  const std::fstream freed{gate};
  std::set<std::string> landed;
  for (int changes = 1; record.behind() && landed.size() < 10; ++changes) {
    record.keep({.phase = Phase::Mission, .name = "route", .restarts = changes}, 0);
    landed.insert(text());
  }
  EXPECT_FALSE(record.behind());
}

TEST_F(RestartRecordTest, ADiskThatHangsIsBehindThoughNobodyWaitsForIt) {
  const std::filesystem::path draft = folder / "saving.new";
  const std::filesystem::path gate = folder / "gate";
  const auto comes = [](const auto& wanted) {
    for (int tries = 0; tries < 1000 && !wanted(); ++tries) {
      std::this_thread::sleep_for(10ms);
    }
    return wanted();
  };
  SavedState record{folder, 200ms};
  record.keep({.phase = Phase::Mission, .name = "route"}, 0);
  ASSERT_TRUE(record.settle(1min));
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  record.keep({.phase = Phase::Mission, .name = "hold"}, 0);
  EXPECT_FALSE(record.behind());
  EXPECT_TRUE(comes([&] { return record.behind(); }));
  std::filesystem::rename(draft, gate);
  const std::fstream freed{gate};
  EXPECT_TRUE(comes([&] { return !record.behind(); }));
}

TEST_F(RestartRecordTest, TriesOnceMoreWhenItEnds) {
  std::filesystem::create_directories(file / "in the way");
  {
    SavedState record{folder};
    record.keep({}, 0);
    record.settle(1min);
    EXPECT_TRUE(record.behind());
    std::filesystem::remove(file / "in the way");
  }
  EXPECT_FALSE(std::filesystem::exists(file));
}

}  // namespace
