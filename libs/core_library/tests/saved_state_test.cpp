#include "poseidon/core/saved_state.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {
using namespace poseidon;
using namespace std::chrono_literals;

struct SlowDiskTest : testing::Test {
  SlowDiskTest() {
    saved.save("Leg", leg, {{one, "one"}});
    block(folder / "revisions");
  }
  static void block(const std::filesystem::path& where) {
    EXPECT_EQ(mkfifo((where / "saving.new").c_str(), S_IRUSR | S_IWUSR), 0);
    std::filesystem::create_hard_link(where / "saving.new", where / "gate");
  }
  std::string refusal(const auto& ask) {
    saved.begin_request();
    try {
      ask();
    } catch (const NotNow& error) {
      return std::string{error.what()}.substr(0, 13);
    }
    return "";
  }
  void hang() {
    EXPECT_EQ(refusal([this] { saved.save("Leg", next, {{two, "two"}}); }), "not confirmed");
  }
  static void answer(const std::filesystem::path& where, const std::string& text) {
    const std::filesystem::path draft = where / "saving.new";
    std::filesystem::remove(draft);
    std::ofstream{draft} << text;
    const std::fstream opened{where / "gate"};
    while (std::filesystem::exists(draft)) {
      std::this_thread::sleep_for(1ms);
    }
  }
  void wait_for_the_disk() {
    for (int tries = 0; tries < 1000 && !refusal([this] { read(); }).empty(); ++tries) {
      std::this_thread::sleep_for(10ms);
    }
  }
  void read() { EXPECT_EQ(saved.revision(one), "one"); }
  static std::filesystem::path fresh(const std::filesystem::path& folder) {
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
    return folder;
  }

  std::filesystem::path folder =
      fresh(std::filesystem::path{testing::TempDir()} /
            testing::UnitTest::GetInstance()->current_test_info()->name());
  std::string one = sha256("one");
  std::string two = sha256("two");
  NameRecord leg{.over = {}, .newest_first = {{.hash = one}}};
  NameRecord next{.over = {}, .newest_first = {{.hash = two}, {.hash = one}}};
  SavedState saved{folder, 500ms};
};

TEST_F(SlowDiskTest, FinishesASaveThatItDidNotConfirmAndThenKnowsIt) {
  bool known = false;
  EXPECT_EQ(refusal([&] { saved.save("Leg", next, {{two, "two"}}, [&known] { known = true; }); }),
            "not confirmed");
  EXPECT_EQ(saved.names().at("Leg"), leg);
  answer(folder / "revisions", "two");
  wait_for_the_disk();
  EXPECT_TRUE(known);
  EXPECT_EQ(saved.names().at("Leg"), next);
  EXPECT_EQ(SavedFiles{folder}.name("Leg"), next);
  saved.remove("Leg");
  EXPECT_TRUE(SavedFiles{folder}.names().empty());
}

TEST_F(SlowDiskTest, RefusesAtOnceWhileAnEarlierSaveHangsAndThenWritesWhatFlies) {
  hang();
  const auto began = std::chrono::steady_clock::now();
  EXPECT_EQ(refusal([this] { saved.remove("Leg"); }), "the disk of t");
  EXPECT_EQ(refusal([this] { read(); }), "the disk of t");
  EXPECT_LT(std::chrono::steady_clock::now() - began, 500ms);
  saved.keep({.phase = Phase::Mission, .name = "route"}, 0);
  EXPECT_FALSE(saved.settle(100ms));
  EXPECT_TRUE(saved.behind());
  answer(folder / "revisions", "two");
  EXPECT_TRUE(saved.settle(1min));
  EXPECT_EQ(SavedState{folder}.interrupted().name, "route");
  EXPECT_FALSE(saved.behind());
}

TEST_F(SlowDiskTest, DropsADeleteThatWaitedBehindWhatFliesAndWasRefused) {
  block(folder);
  saved.keep({.phase = Phase::Mission, .name = "route"}, 0);
  EXPECT_EQ(refusal([this] { saved.remove("Leg"); }), "the disk of t");
  answer(folder, "0 route\n");
  EXPECT_TRUE(saved.settle(1min));
  wait_for_the_disk();
  EXPECT_EQ(SavedFiles{folder}.name("Leg"), leg);
}

TEST_F(SlowDiskTest, ARequestWaitsForTheDiskNoLongerInAllThanOnce) {
  hang();
  answer(folder / "revisions", "two");
  std::this_thread::sleep_for(100ms);
  EXPECT_THROW(read(), NotNow);
  wait_for_the_disk();
  read();
}

TEST_F(SlowDiskTest, ReadsARevisionOnce) {
  read();
  std::filesystem::remove_all(folder / "revisions");
  read();
}

TEST_F(SlowDiskTest, BeforeTheFirstRequestItWaitsAsLongAsTheDiskTakes) {
  std::jthread disk{[this] {
    std::this_thread::sleep_for(700ms);
    answer(folder / "revisions", "two");
  }};
  saved.save("Leg", next, {{two, "two"}});
  EXPECT_EQ(SavedFiles{folder}.name("Leg"), next);
}

}  // namespace
