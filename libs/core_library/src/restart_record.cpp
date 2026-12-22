#include "poseidon/core/restart_record.hpp"

#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <istream>
#include <mutex>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "poseidon/core/disk.hpp"

namespace poseidon {

RestartRecord::RestartRecord(std::filesystem::path file) : file_{std::move(file)} {
  if (file_.empty()) {
    return;
  }
  std::error_code unseen;
  if (std::filesystem::exists(file_, unseen)) {
    std::ifstream left{file_};
    const bool read =
        static_cast<bool>(std::getline(left >> found_.restarts >> std::ws, found_.name));
    if (!read || found_.restarts < 0 || found_.restarts > kMostRestarts) {
      found_ = {.name = "unknown"};
    }
  }
  kept_ = found_;
  thread_ = std::jthread{[this](const std::stop_token& ended) { work(ended); }};
}

void RestartRecord::keep(Mission flying, double uptime) {
  if (file_.empty()) {
    return;
  }
  if (uptime > kSteadySeconds) {
    flying.restarts = 0;
  }
  {
    const std::scoped_lock lock{mutex_};
    if (flying.name == kept_.name && flying.restarts == kept_.restarts) {
      return;
    }
    kept_ = std::move(flying);
    ++asked_;
  }
  changed_.notify_all();
}

bool RestartRecord::settle(std::chrono::duration<double> patience) {
  std::unique_lock lock{mutex_};
  const bool in_time =
      changed_.wait_for(lock, patience, [this, last = asked_] { return written_ >= last; });
  if (!in_time) {
    failed_ = true;
  }
  return in_time;
}

void RestartRecord::work(const std::stop_token& ended) {
  std::unique_lock lock{mutex_};
  // Told to end, it still writes what waits.
  while (changed_.wait(lock, ended, [this] { return written_ != asked_; })) {
    const Mission flying = kept_;
    const std::uint64_t now = asked_;
    lock.unlock();
    try {
      write(flying);
    } catch (const std::exception&) {
      failed_ = true;
    }
    lock.lock();
    written_ = now;
    changed_.notify_all();
  }
}

void RestartRecord::write(const Mission& flying) const {
  if (flying.name.empty()) {
    std::filesystem::remove(file_);
  } else {
    replace(file_, std::format("{} {}\n", flying.restarts, flying.name));
  }
  sync(file_.parent_path());
}

}  // namespace poseidon
