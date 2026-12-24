#include "poseidon/core/sighting.hpp"

#include <gtest/gtest.h>

#include <optional>

namespace {
using namespace poseidon;

const Sighting kSeen{.wall_seconds = 10'000, .seconds_since_boot = 500, .boot_id = "first"};

TEST(Sighting, CountsBySecondsUpWithinOneBootWhateverTheClockSays) {
  for (const int wall : {0, 10'000, 999'999}) {
    EXPECT_EQ(
        kSeen.seconds_until({.wall_seconds = wall, .seconds_since_boot = 620, .boot_id = "first"}),
        120);
  }
}

TEST(Sighting, CountsByTheClockOverAPowerCut) {
  EXPECT_EQ(
      kSeen.seconds_until({.wall_seconds = 10'090, .seconds_since_boot = 60, .boot_id = "second"}),
      90);
}

TEST(Sighting, DoesNotTrustAClockThatDidNotRunOnWhileTheComputerWasOff) {
  for (const int wall : {0, 9'000, 10'030, 10'060, 10'070}) {
    EXPECT_FALSE(
        kSeen.seconds_until({.wall_seconds = wall, .seconds_since_boot = 60, .boot_id = "second"})
            .has_value())
        << wall;
  }
}

TEST(Sighting, CountsByTheClockOnceItShowsTheComputerOffForLongerThanASightCanBeOld) {
  EXPECT_EQ(
      kSeen.seconds_until({.wall_seconds = 10'071, .seconds_since_boot = 60, .boot_id = "second"}),
      71);
}

TEST(Sighting, DoesNotTrustASightThatIsStillToCome) {
  EXPECT_FALSE(
      kSeen.seconds_until({.wall_seconds = 10'000, .seconds_since_boot = 499, .boot_id = "first"})
          .has_value());
}

TEST(Sighting, TakesNoTwoBootsWithoutANameForTheSame) {
  const Sighting unnamed{.wall_seconds = 10'000, .seconds_since_boot = 500, .boot_id = ""};
  EXPECT_FALSE(unnamed.seconds_until(unnamed).has_value());
}

TEST(Sighting, IsReadBackFromItsText) {
  const Sighting now = Sighting::now();
  EXPECT_FALSE(now.boot_id.empty());
  EXPECT_GT(now.seconds_since_boot, 0);
  EXPECT_EQ(Sighting::from_text(now.text()), now);
  for (const char* damaged : {"", "seen", "seen 12", "seen soon 12 first", "left 12 12 first"}) {
    EXPECT_EQ(Sighting::from_text(damaged), std::nullopt) << damaged;
  }
}
}  // namespace
