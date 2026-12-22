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
namespace {
constexpr std::chrono::seconds kRetry{1};
}  // namespace

RestartRecord::RestartRecord(std::filesystem::path file) : file_{std::move(file)} {
  if (file_.empty()) {
    return;
  }
  std::error_code unseen;
  if (std::filesystem::exists(file_, unseen)) {
    std::ifstream left{file_};
    const bool read =
        static_cast<bool>(std::getline(left >> found_.restarts >> std::ws, found_.name));
    if (!read || found_.restarts < 0 || found_.restarts > kLeftIdle) {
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
  if (uptime > kSteadySeconds && flying.restarts != kLeftIdle) {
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

void RestartRecord::settle(std::chrono::duration<double> patience) {
  std::unique_lock lock{mutex_};
  if (!changed_.wait_for(lock, patience, [this, last = asked_] { return written_ >= last; })) {
    failing_ = true;
  }
}

bool RestartRecord::failing() {
  const std::scoped_lock lock{mutex_};
  return failing_;
}

void RestartRecord::work(const std::stop_token& ended) {
  const auto waits = [this] { return written_ != asked_; };
  std::unique_lock lock{mutex_};
  while (true) {
    if (failing_) {
      changed_.wait_for(lock, ended, kRetry, waits);
    } else if (!changed_.wait(lock, ended, waits)) {
      return;
    }
    const bool last = ended.stop_requested();  // told to end, it tries what is behind once more
    const Mission flying = kept_;
    const std::uint64_t now = asked_;
    lock.unlock();
    bool failed = false;
    try {
      write(flying);
    } catch (const std::exception&) {
      failed = true;
    }
    lock.lock();
    // A slow write that succeeds changes nothing while a newer one waits.
    failing_ = failed || (failing_ && asked_ != now);
    written_ = now;
    changed_.notify_all();
    if (last) {
      return;
    }
  }
}

void RestartRecord::write(const Mission& flying) const {
  // Of a Core left idle the old count goes first. Were it still there because the disk refuses the
  // new one, as a full disk does, the next start would fly the fallback tree.
  if (flying.name.empty() || flying.restarts == kLeftIdle) {
    std::filesystem::remove(file_);
    sync(file_.parent_path());
  }
  if (!flying.name.empty()) {
    replace(file_, std::format("{} {}\n", flying.restarts, flying.name));
    sync(file_.parent_path());
  }
}

}  // namespace poseidon
