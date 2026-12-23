#include "poseidon/core/team/neighbour.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {
using poseidon::Capacity;
using poseidon::team::cost_of;
using poseidon::team::Neighbour;

constexpr Capacity kRadio{.frame = 200, .turn_s = 0.5, .air_s = 0.01};
constexpr Capacity kSound{.frame = 32, .turn_s = 9.6, .air_s = 3.2};

struct NeighbourTest : testing::Test {
  NeighbourTest() { robot.hear(0, kRadio, 0); }
  void hear(int count) {
    now += 0.5;
    EXPECT_TRUE(robot.hear(now, kRadio, static_cast<std::uint8_t>(count)));
  }
  double now = 0;
  Neighbour robot;
};

TEST_F(NeighbourTest, LossIsMeasuredByTheCountAlsoWhereItTurnsOver) {
  for (int count = 1; count < 600; ++count) {
    hear(count);
  }
  EXPECT_EQ(robot.loss(), 0);
  for (int count = 600; count < 1200; count += 2) {
    hear(count);
    hear(count);
  }
  EXPECT_NEAR(robot.loss(), 0.5, 0.03);
  for (int count = 1199; count < 1250; ++count) {
    hear(count);
  }
  EXPECT_LT(robot.loss(), 0.01);
}

TEST_F(NeighbourTest, FramesThatSwapPlacesAreNoLoss) {
  for (int pair = 0; pair < 300; pair += 2) {
    hear(pair + 1);
    hear(pair);
  }
  EXPECT_EQ(robot.loss(), 0);
}

TEST_F(NeighbourTest, AFrameIsLateUpToSixteenBack) {
  hear(1);
  hear(1 - 16);
  hear(2);
  EXPECT_EQ(robot.loss(), 0);
}

TEST_F(NeighbourTest, ACountFarBackIsARobotThatBeganAgainAndNoLoss) {
  hear(1);
  hear(1 - 17);
  hear(1 - 16);
  EXPECT_EQ(robot.loss(), 0);
  hear(1 - 14);
  EXPECT_NEAR(robot.loss(), 0.09, 1e-9);
}

TEST_F(NeighbourTest, AnAbsenceOrAQuickRestartIsTakenForThreeLostFrames) {
  hear(100);
  EXPECT_NEAR(robot.loss(), 0.2439, 1e-9);
  for (int count = 101; count <= 200; ++count) {
    hear(count);
  }
  hear(1);
  EXPECT_NEAR(robot.loss(), 0.2439, 1e-4);
}

TEST_F(NeighbourTest, AWorseLinkNeverMeasuresBetter) {
  constexpr int kTurns = 20'000;
  constexpr std::uint64_t kPrime = 2'147'483'647;
  double least = 0;
  std::uint64_t random = 1;
  for (const double real : {0.1, 0.3, 0.5, 0.7, 0.9}) {
    Neighbour other;
    double sum = 0;
    for (int turn = 0; turn < kTurns; ++turn) {
      random = random * 48'271 % kPrime;
      if (static_cast<double>(random) > real * static_cast<double>(kPrime)) {
        other.hear(turn * kSound.turn_s, kSound, static_cast<std::uint8_t>(turn));
      }
      sum += other.loss();
    }
    EXPECT_GT(sum / kTurns, least + 0.05) << real;
    least = sum / kTurns;
  }
}

TEST_F(NeighbourTest, IsLostAfterThreeSilentTurnsAndAtLeastThreeSeconds) {
  EXPECT_FALSE(robot.is_lost(29, kSound));
  EXPECT_TRUE(robot.is_lost(30, kSound));
  EXPECT_FALSE(robot.is_lost(3, kRadio));
  EXPECT_TRUE(robot.is_lost(3.1, kRadio));
  hear(1);
  EXPECT_FALSE(robot.is_lost(3.4, kRadio));
}

TEST_F(NeighbourTest, OnlySoManyFramesAreHeardInASecond) {
  int heard = 1;
  for (int frame = 1; frame <= 1000; ++frame) {
    heard += robot.hear(0.5, kRadio, static_cast<std::uint8_t>(frame)) ? 1 : 0;
  }
  EXPECT_EQ(heard, 28);
  EXPECT_TRUE(robot.hear(1.5, kRadio, 0));
}

TEST_F(NeighbourTest, TheCostMovesOnlyWhenItIsClearlyOutOfItsStep) {
  EXPECT_DOUBLE_EQ(cost_of(0), 0.2);
  EXPECT_NEAR(cost_of(15), 1350, 1);
  Neighbour other;
  std::uint8_t count = 0;
  double time = 0;
  const auto step_at = [&](double loss) {
    while (other.loss() < loss) {
      other.hear(time += 10, kSound, count += 2);
    }
    return other.step();
  };
  other.hear(0, kSound, 0);
  EXPECT_EQ(step_at(0), 6);
  EXPECT_EQ(step_at(0.1), 6);
  EXPECT_EQ(step_at(0.45), 7);
}
}  // namespace
