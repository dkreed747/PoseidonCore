#include "poseidon/core/saved_state.hpp"

#include <chrono>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <istream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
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
constexpr std::string_view kIdle = "idle\n";
void write(const std::filesystem::path& file, const std::string& text) {
  try {
    if (text.empty()) {
      std::filesystem::remove(file);
    } else {
      replace(file, text);
    }
  } catch (const std::exception&) {
    if (text.starts_with(kIdle)) {
      std::filesystem::remove(file);
      sync(file.parent_path());
    }
    throw;
  }
  sync(file.parent_path());
}

std::exception_ptr error_of(const std::function<void()>& run) {
  try {
    run();
  } catch (...) {
    return std::current_exception();
  }
  return nullptr;
}
}  // namespace

SavedState::SavedState(const std::filesystem::path& folder)
    : file_{folder.empty() ? std::filesystem::path{} : folder / "interrupted"} {
  if (file_.empty()) {
    return;
  }
  read_interrupted();
  thread_ = std::jthread{[this](const std::stop_token& ended) { thread_main(ended); }};
}

void SavedState::read_interrupted() {
  std::error_code unseen;
  if (!std::filesystem::exists(file_, unseen)) {
    return;
  }
  std::ostringstream text;
  text << std::ifstream{file_}.rdbuf();
  flying_.text = std::move(text).str();
  if (flying_.text.starts_with(kIdle)) {
    idle_since_ = flying_.text.substr(kIdle.size());
    return;
  }
  std::istringstream left{flying_.text};
  const bool read =
      static_cast<bool>(std::getline(left >> interrupted_.restarts >> std::ws, interrupted_.name));
  if (!read || interrupted_.restarts < 0 || interrupted_.restarts > kMostRestarts) {
    interrupted_ = {.name = "unknown"};
    flying_.text = "damaged";
  }
}

void SavedState::keep(Mission flying, double uptime) {
  if (uptime > kSteadySeconds) {
    flying.restarts = 0;
  }
  keep(flying.name.empty() ? "" : std::format("{} {}\n", flying.restarts, flying.name));
}

void SavedState::keep_idle(const std::string& why) { keep(std::string{kIdle} + why); }

void SavedState::keep(std::string text) {
  if (file_.empty()) {
    return;
  }
  {
    const std::scoped_lock lock{mutex_};
    if (text == flying_.text) {
      return;
    }
    flying_.text = std::move(text);
    ++flying_.changes;
  }
  changed_.notify_all();
}

bool SavedState::settle(Seconds patience) {
  Lock lock{mutex_};
  const bool in_time = changed_.wait_for(
      lock, patience, [this, last = flying_.changes] { return flying_.tried >= last; });
  if (!in_time) {
    flying_.behind = true;
  }
  return in_time;
}

bool SavedState::behind() {
  const std::scoped_lock lock{mutex_};
  return flying_.behind;
}

void SavedState::thread_main(const std::stop_token& ended) {
  const auto waits = [this] { return flying_.tried != flying_.changes; };
  Lock lock{mutex_};
  while (true) {
    if (flying_.behind) {
      changed_.wait_for(lock, ended, kRetry, waits);
    } else if (!changed_.wait(lock, ended, waits)) {
      return;
    }
    const bool last = ended.stop_requested();
    thread_write_flying(lock);
    if (last) {
      return;
    }
  }
}

void SavedState::thread_write_flying(Lock& lock) {
  if (!flying_.behind && flying_.tried == flying_.changes) {
    return;
  }
  const std::string text = flying_.text;
  const std::uint64_t now = flying_.changes;
  lock.unlock();
  const bool failed = error_of([&] { write(file_, text); }) != nullptr;
  lock.lock();
  flying_.behind = failed || (flying_.behind && flying_.changes != now);
  flying_.tried = now;
  changed_.notify_all();
}

}  // namespace poseidon
