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

class SavedState {
 public:
  static constexpr int kMostRestarts = 3;
  static constexpr double kSteadySeconds = 3600;
  using Seconds = std::chrono::duration<double>;

  explicit SavedState(const std::filesystem::path& folder);
  SavedState(const SavedState&) = delete;
  SavedState& operator=(const SavedState&) = delete;
  SavedState(SavedState&&) = delete;
  SavedState& operator=(SavedState&&) = delete;
  ~SavedState() = default;

  [[nodiscard]] const Mission& interrupted() const { return interrupted_; }
  [[nodiscard]] const std::string& idle_since() const { return idle_since_; }
  void keep(Mission flying, double uptime);
  void keep_idle(const std::string& why);
  bool settle(Seconds patience);
  [[nodiscard]] bool behind();

 private:
  using Lock = std::unique_lock<std::mutex>;

  struct Flying {
    std::string text;
    std::uint64_t changes = 0;
    std::uint64_t tried = 0;
    bool behind = false;
  };

  void read_interrupted();
  void keep(std::string text);
  void thread_main(const std::stop_token& ended);
  void thread_write_flying(Lock& lock);

  std::filesystem::path file_;
  Mission interrupted_;
  std::string idle_since_;

  std::mutex mutex_;
  std::condition_variable_any changed_;
  Flying flying_;
  std::jthread thread_;
};

}  // namespace poseidon
