#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <stop_token>
#include <thread>

#include "poseidon/core/engine/engine.hpp"

namespace poseidon {

// What survives a restart of the Core: a file that names the mission for as long as it, or the
// fallback tree for it, flies, and counts the starts in a row that found it. A thread of its own
// writes, as a disk may be slow and the tick must not be.
class RestartRecord {
 public:
  // The starts in a row that may find a mission and fly the fallback tree. The next stays idle.
  static constexpr int kMostRestarts = 3;
  // The count once a restart has left the Core idle. It stays on record until a mission starts, so
  // that one more restart still finds what was interrupted, and flies nothing.
  static constexpr int kLeftIdle = kMostRestarts + 1;
  // A Core up for longer than this, in seconds, stayed up: the count begins again. So a long hold
  // outlives a few unrelated restarts, and a tree that ends the Core sooner runs out of them.
  static constexpr double kSteadySeconds = 3600;

  // Reads what the last run left there. An empty path: nothing is kept.
  explicit RestartRecord(std::filesystem::path file);
  RestartRecord(const RestartRecord&) = delete;
  RestartRecord& operator=(const RestartRecord&) = delete;
  RestartRecord(RestartRecord&&) = delete;
  RestartRecord& operator=(RestartRecord&&) = delete;
  // Returns once what was kept last is written.
  ~RestartRecord() = default;

  // The mission that was flying when the last run ended, by its name and its restarts. No name:
  // none was. A file that cannot be read is a mission too, "unknown": something was flying.
  [[nodiscard]] const Mission& found() const { return found_; }
  // Makes the file say this, or removes it when nothing flies. Does not wait for the disk. `uptime`
  // is the Core's, in seconds.
  void keep(Mission flying, double uptime);
  // Returns once what was kept before is on the disk, or has failed to be. One that takes longer
  // than this counts as failed, and still goes on.
  void settle(std::chrono::duration<double> patience);
  // Whether a write has failed since the last call of this.
  bool take_failure() { return failed_.exchange(false); }

 private:
  void work(const std::stop_token& ended);
  void write(const Mission& flying) const;

  std::filesystem::path file_;
  Mission found_;
  std::mutex mutex_;
  std::condition_variable_any changed_;
  Mission kept_;               // guarded by mutex_, and so are the two below
  std::uint64_t asked_ = 0;    // how often kept_ has changed
  std::uint64_t written_ = 0;  // which of those the disk has. What came between was never written
  std::atomic<bool> failed_{false};
  std::jthread thread_;  // last, so it ends before what it uses
};

}  // namespace poseidon
