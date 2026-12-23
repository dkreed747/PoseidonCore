#include "poseidon/core/restart_record.hpp"

#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <istream>
#include <mutex>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "poseidon/core/disk.hpp"

namespace poseidon {
namespace {
constexpr std::chrono::seconds kRetry{1};
// Before the note of a Core left idle. Any other record begins with a count.
constexpr std::string_view kIdle = "idle\n";
}  // namespace

RestartRecord::RestartRecord(std::filesystem::path file) : file_{std::move(file)} {
  if (file_.empty()) {
    return;
  }
  std::error_code unseen;
  if (std::filesystem::exists(file_, unseen)) {
    std::ostringstream text;
    text << std::ifstream{file_}.rdbuf();  // no text where it cannot be read
    kept_ = std::move(text).str();
    if (kept_.starts_with(kIdle)) {
      note_ = kept_.substr(kIdle.size());
    } else {
      std::istringstream left{kept_};
      const bool read =
          static_cast<bool>(std::getline(left >> found_.restarts >> std::ws, found_.name));
      if (!read || found_.restarts < 0 || found_.restarts > kMostRestarts) {
        found_ = {.name = "unknown"};
        kept_ = "damaged";  // which nobody keeps, so what is kept next replaces or removes it
      }
    }
  }
  thread_ = std::jthread{[this](const std::stop_token& ended) { work(ended); }};
}

void RestartRecord::keep(Mission flying, double uptime) {
  if (uptime > kSteadySeconds) {
    flying.restarts = 0;
  }
  keep(flying.name.empty() ? "" : std::format("{} {}\n", flying.restarts, flying.name));
}

void RestartRecord::keep_idle(const std::string& note) { keep(std::string{kIdle} + note); }

void RestartRecord::keep(std::string text) {
  if (file_.empty()) {
    return;
  }
  {
    const std::scoped_lock lock{mutex_};
    if (text == kept_) {
      return;
    }
    kept_ = std::move(text);
    ++asked_;
  }
  changed_.notify_all();
}

bool RestartRecord::settle(std::chrono::duration<double> patience) {
  std::unique_lock lock{mutex_};
  const bool in_time =
      changed_.wait_for(lock, patience, [this, last = asked_] { return written_ >= last; });
  if (!in_time) {
    failing_ = true;
  }
  return in_time;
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
    const std::string text = kept_;
    const std::uint64_t now = asked_;
    lock.unlock();
    bool failed = false;
    try {
      write(text);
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

void RestartRecord::write(const std::string& text) const {
  // Of a Core left idle the old count goes first. Were it still there because the disk refuses the
  // note, as a full disk does, the next start would fly the fallback tree.
  if (text.empty() || text.starts_with(kIdle)) {
    std::filesystem::remove(file_);
    sync(file_.parent_path());
  }
  if (!text.empty()) {
    replace(file_, text);
    sync(file_.parent_path());
  }
}

}  // namespace poseidon
