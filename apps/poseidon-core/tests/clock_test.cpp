// The time of each tick, from the first column of a track.
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <fstream>
#include <string>
#include <vector>

namespace {
std::vector<double> times(const char* path) {
  std::ifstream track{path};
  std::string line;
  std::getline(track, line);  // the names of the columns
  std::vector<double> times;
  while (std::getline(track, line)) {
    times.push_back(std::stod(line));
  }
  return times;
}

TEST(Clock, HeadlessItIsTheTicksNumberTimesATenthOfASecond) {
  const std::vector<double> seen = times(TRACK);
  ASSERT_GT(seen.size(), 100);
  for (std::size_t tick = 0; tick < seen.size(); ++tick) {
    ASSERT_NEAR(seen[tick], 0.1 * static_cast<double>(tick + 1), 0.001);
  }
}

// Each tick of this flight takes 0.35 s. A slower machine only makes the gaps longer.
TEST(Clock, InRealTimeATickThatOverranIsFollowedByTheNextOneDue) {
  const std::vector<double> seen = times(SLOW_TRACK);
  ASSERT_GT(seen.size(), 2);
  EXPECT_GT(seen.front(), 0.1);  // when the tick began, not when it was due
  for (std::size_t tick = 1; tick < seen.size(); ++tick) {
    const double ended = seen[tick - 1] + 0.35;
    const double due = (std::floor(ended * 10) + 1) / 10;
    EXPECT_GT(seen[tick], due - 0.0001);  // a track has six digits
  }
}
}  // namespace
