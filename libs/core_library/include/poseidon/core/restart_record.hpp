#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <stop_token>
#include <string>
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
  // Why an earlier restart left the Core idle, if no mission has started since. Then none is found.
  [[nodiscard]] const std::string& note() const { return note_; }
  // Makes the file say this, or removes it when nothing flies. Does not wait for the disk, and
  // tries again each second while it fails. `uptime` is the Core's, in seconds.
  void keep(Mission flying, double uptime);
  // The same for a Core that a restart has left idle: makes the file say why. No start that finds
  // it flies anything.
  void keep_idle(const std::string& note);
  // Returns once what was kept before is on the disk, or has failed to be, or this has passed.
  void settle(std::chrono::duration<double> patience);
  // Whether the file is behind what flies: the last write failed, or outlasted a `settle`. Ends
  // with the write that succeeds.
  [[nodiscard]] bool failing();

 private:
  void work(const std::stop_token& ended);
  void keep(std::string text);
  void write(const std::string& text) const;

  std::filesystem::path file_;
  Mission found_;
  std::string note_;
  std::mutex mutex_;
  std::condition_variable_any changed_;
  std::string kept_;  // what the file is to say, or empty for no file. This is guarded by mutex_,
                      // and so are the three below
  std::uint64_t asked_ = 0;    // how often kept_ has changed
  std::uint64_t written_ = 0;  // which of those was tried last. What came between was never written
  bool failing_ = false;
  std::jthread thread_;  // last, so it ends before what it uses
};

}  // namespace poseidon
