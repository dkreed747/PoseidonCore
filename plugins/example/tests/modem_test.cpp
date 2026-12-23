#include "../src/modem.cpp"  // NOLINT(bugprone-suspicious-include)

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
struct FakeMesh : poseidon::Mesh {
  std::vector<std::byte> next_frame() override {
    const std::scoped_lock lock{mutex};
    ++asked;
    return std::vector<std::byte>(is_silent ? 0 : 64);
  }
  void hear(std::span<const std::byte> frame) override {
    const std::scoped_lock lock{mutex};
    frames += frame.size() == 64 ? 1 : 0;
    others += frame.size() == 64 ? 0 : 1;
  }
  int heard() {
    const std::scoped_lock lock{mutex};
    return frames;
  }
  std::mutex mutex;
  bool is_silent = false;
  int asked = 0;
  int frames = 0;
  int others = 0;
};

TEST(ModemLink, CarriesFramesAndTakesTheOtherLeavingAsNormal) {
  FakeMesh here;
  FakeMesh there;
  const ModemLink link{here, {{"every", 0.01}}};
  for (int visit = 1; visit <= 2; ++visit) {
    const int before = here.heard();
    const ModemLink other{there, {{"every", 0.01}}};
    for (int tries = 0; tries < 1000 && here.heard() == before; ++tries) {
      std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    EXPECT_GT(here.heard(), before);
  }
  EXPECT_GT(there.heard(), 0);
}

TEST(ModemLink, SendsNothingForASilentRobotAndGoesOnHearing) {
  FakeMesh silent;
  FakeMesh other;
  silent.is_silent = true;
  const ModemLink first{silent, {{"every", 0.01}}};
  const ModemLink second{other, {{"every", 0.01}}};
  const auto asked = [&silent] {
    const std::scoped_lock lock{silent.mutex};
    return silent.asked;
  };
  for (int tries = 0; tries < 1000 && (asked() < 10 || silent.heard() < 10); ++tries) {
    std::this_thread::sleep_for(std::chrono::milliseconds{10});
  }
  EXPECT_GE(asked(), 10);
  EXPECT_GE(silent.heard(), 10);
  {
    const std::scoped_lock both{silent.mutex, other.mutex};
    EXPECT_EQ(other.frames + other.others, 0);
    silent.is_silent = false;
  }
  for (int tries = 0; tries < 1000 && other.heard() == 0; ++tries) {
    std::this_thread::sleep_for(std::chrono::milliseconds{10});
  }
  EXPECT_GT(other.heard(), 0);
}

TEST(ModemLink, RefusesASettingItCannotUse) {
  FakeMesh mesh;
  EXPECT_THROW((ModemLink{mesh, {{"every", 0}}}), std::invalid_argument);
  EXPECT_THROW((ModemLink{mesh, {{"every", 1e300}}}), std::invalid_argument);
  EXPECT_THROW((ModemLink{mesh, {{"rate", 100}}}), std::invalid_argument);
}
}  // namespace
