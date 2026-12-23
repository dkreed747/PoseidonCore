#include "poseidon/core/restart_record.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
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

RestartRecord::RestartRecord(std::filesystem::path file, Store* unsaved)
    : file_{std::move(file)}, unsaved_{unsaved} {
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
  left_ = found_.name;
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
  // Behind a mission with edits that has had its time there is nothing to wait for.
  const auto over = [this, last = asked_] { return written_ >= last || (failing_ && edited_); };
  const bool in_time = changed_.wait_for(lock, patience, over) && !(failing_ && edited_);
  if (!in_time) {
    failing_ = true;
  }
  return in_time;
}

bool RestartRecord::failing() {
  const std::scoped_lock lock{mutex_};
  return failing_;
}

std::string RestartRecord::keep_edited(Store::Kept edited, std::chrono::duration<double> patience) {
  std::unique_lock lock{mutex_};
  if (failing_) {
    return "the restart record cannot be written";
  }
  edited_ = std::move(edited);
  changed_.notify_all();
  if (!changed_.wait_for(lock, patience, [this] { return !edited_; })) {
    failing_ = true;
    return "the disk of the 'state' folder is too slow";
  }
  return unkept_;
}

void RestartRecord::work(const std::stop_token& ended) {
  const auto waits = [this] { return written_ != asked_ || edited_; };
  std::string next;  // the mission with edits that is to fly
  std::unique_lock lock{mutex_};
  while (true) {
    if (failing_) {
      changed_.wait_for(lock, ended, kRetry, waits);
    } else if (!changed_.wait(lock, ended, waits)) {
      return;
    }
    if (edited_) {
      const Store::Kept edited = *edited_;
      lock.unlock();
      std::string unkept;
      try {
        unsaved_->put(edited);
        next = edited.revision.key();
      } catch (const std::exception& error) {
        unkept = error.what();
      }
      lock.lock();
      if (edited_->revision == edited.revision) {  // else another came, as this took too long
        unkept_ = unkept;
        edited_.reset();
        changed_.notify_all();
      }
      continue;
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
    if (!failed) {
      lock.unlock();
      if (flying.name == next) {
        next.clear();
      }
      forget(flying.name, next);
      lock.lock();
    }
    if (last) {
      return;
    }
  }
}

void RestartRecord::write(const Mission& flying) const {
  try {
    if (flying.name.empty()) {
      std::filesystem::remove(file_);
    } else {
      replace(file_, std::format("{} {}\n", flying.restarts, flying.name));
    }
  } catch (const std::exception&) {
    // A full disk still takes away: the hash of a mission that does not fly any more.
    std::string line;
    std::getline(std::ifstream{file_}, line);
    if (const std::size_t hash = line.find('@');
        hash != std::string::npos && !line.ends_with(" " + flying.name)) {
      std::filesystem::resize_file(file_, hash);
      sync(file_);
    }
    throw;
  }
  sync(file_.parent_path());
}

void RestartRecord::forget(const std::string& named, const std::string& next) {
  if (unsaved_ == nullptr) {
    return;
  }
  if (!named.empty() && named != left_) {
    left_.clear();
  }
  const auto gone = [&](const Revision& edited) {
    const std::string key = edited.key();
    return key != named && key != next && key != left_;
  };
  try {
    if (std::ranges::any_of(unsaved_->read(), gone, &Store::Kept::revision)) {
      unsaved_->remove(gone);
    }
  } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch): the next write tries again
  }
}

}  // namespace poseidon
