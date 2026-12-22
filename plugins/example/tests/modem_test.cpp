#include "../src/modem.cpp"  // NOLINT(bugprone-suspicious-include): the link is private to it

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
// Stands in for the Core: always sends the same frame, and counts what it hears.
struct FakeMesh : poseidon::Mesh {
  std::vector<std::byte> next_frame() override { return std::vector<std::byte>(64); }
  void hear(std::span<const std::byte> frame) override {
    const std::scoped_lock lock{mutex};
    frames += frame.size() == 64 ? 1 : 0;
  }
  int heard() {
    const std::scoped_lock lock{mutex};
    return frames;
  }
  std::mutex mutex;  // the link calls from its own thread
  int frames = 0;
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

TEST(ModemLink, RefusesASettingItCannotUse) {
  FakeMesh mesh;
  EXPECT_THROW((ModemLink{mesh, {{"every", 0}}}), std::invalid_argument);
  EXPECT_THROW((ModemLink{mesh, {{"every", 1e300}}}), std::invalid_argument);
  EXPECT_THROW((ModemLink{mesh, {{"rate", 100}}}), std::invalid_argument);
}
}  // namespace
