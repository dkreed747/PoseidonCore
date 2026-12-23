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
#include <set>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "poseidon/core/disk.hpp"
#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {
constexpr std::chrono::seconds kRetry{1};
constexpr std::string_view kIdle = "idle\n";
constexpr std::string_view kSlow =
    "the disk of the 'state' folder does not answer in time. Nothing changed: try again later";
constexpr std::string_view kUnconfirmed =
    "not confirmed: the disk of the 'state' folder does not answer in time, and may still do this. "
    "Do it again later to be sure: twice does no harm";

void refuse_unless(bool same, const std::string& name) {
  if (!same) {
    throw NotNow{std::format(
        "what is saved under '{}' has changed on the disk since this Core started. Start the Core "
        "again first",
        name)};
  }
}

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

SavedState::SavedState(const std::filesystem::path& folder, Seconds patience,
                       std::uint64_t bytes_kept_free)
    : file_{folder.empty() ? std::filesystem::path{} : folder / "interrupted"},
      starts_file_{folder / "starts"},
      patience_{patience},
      files_{folder, bytes_kept_free} {
  if (file_.empty()) {
    return;
  }
  read_interrupted();
  read_starts();
  read_names();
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
  std::string key;
  std::getline(left >> interrupted_.restarts >> std::ws, key);
  const auto mission = left ? revision_of(key) : std::nullopt;
  if (!mission || interrupted_.restarts < 0 || interrupted_.restarts > kMostRestarts) {
    interrupted_ = {.name = "unknown"};
    flying_.text = "damaged";
    return;
  }
  interrupted_.name = mission->name;
  interrupted_.hash = mission->hash;
}

void SavedState::read_starts() {
  if (!(std::ifstream{starts_file_} >> starts_)) {
    starts_ = 0;
  }
}

std::uint64_t SavedState::count_start() {
  const std::uint64_t start = starts_ + 1;
  {
    const std::scoped_lock lock{mutex_};
    uncounted_start_ = std::format("{}\n", start);
  }
  changed_.notify_all();
  return start;
}

void SavedState::keep(Mission flying, double uptime) {
  if (uptime > kSteadySeconds) {
    flying.restarts = 0;
  }
  const Revision revision{.name = flying.name, .hash = flying.hash};
  keep(flying.name.empty() ? "" : std::format("{} {}\n", flying.restarts, revision.key()));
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
  return flying_.behind || start_failed_;
}

void SavedState::read_names() {
  if (files_.has_old_library()) {
    old_library_ = files_.old_library();
  }
  try {
    names_ = files_.names();
  } catch (const std::exception& error) {
    unread_ = std::format(
        "this Core could not read what is saved when it started, so it changes nothing there. "
        "Start the Core again first: {}",
        error.what());
  }
}

void SavedState::begin_request() {
  left_for_request_ = patience_;
  std::shared_ptr<Job> ended;
  {
    const std::scoped_lock lock{mutex_};
    if (job_ == nullptr || !job_->done) {
      return;
    }
    ended = std::move(job_);
  }
  if (!ended->error) {
    ended->then();
  }
}

SavedState::Changing SavedState::changing() {
  const std::scoped_lock lock{mutex_};
  return job_ == nullptr ? Changing{} : job_->changes;
}

std::expected<std::string, std::string> SavedState::revision(const std::string& hash) {
  if (const auto known = read_.find(hash); known != read_.end()) {
    return known->second;
  }
  const auto text = std::make_shared<std::expected<std::string, std::string>>();
  ask(kSlow, {.run = [this, hash, text] { *text = files_.revision(hash); },
              .then =
                  [this, hash, text] {
                    if (*text) {
                      if (read_.size() == kMostRead) {
                        read_.clear();
                      }
                      read_.emplace(hash, **text);
                    }
                  },
              .changes = {}});
  return *text;
}

void SavedState::save(const std::string& name, const NameRecord& record,
                      const std::map<std::string, std::string>& revisions,
                      std::function<void()> then) {
  ask(kUnconfirmed, {.run =
                         [this, name, before = known_as(name), record, revisions] {
                           refuse_unless(files_.name(name) == before, name);
                           for (const auto& [hash, text] : revisions) {
                             files_.write_revision(hash, text);
                           }
                           files_.write_name(name, record);
                         },
                     .then =
                         [this, name, record, then = std::move(then)] {
                           names_.insert_or_assign(name, record);
                           if (then) {
                             then();
                           }
                         },
                     .changes = {.name = name, .erased = {}}});
}

void SavedState::remove(const std::string& name, std::function<void()> then) {
  ask(kUnconfirmed, {.run =
                         [this, name, before = known_as(name)] {
                           refuse_unless(files_.name(name) == before, name);
                           files_.remove_name(name);
                         },
                     .then =
                         [this, name, then = std::move(then)] {
                           names_.erase(name);
                           if (then) {
                             then();
                           }
                         },
                     .changes = {.name = name, .erased = {}}});
}

std::vector<SavedFiles::Unneeded> SavedState::unneeded(const std::set<std::string>& needed_digits) {
  const auto found = std::make_shared<std::vector<SavedFiles::Unneeded>>();
  ask(kSlow, {.run = [this, needed_digits, found] { *found = files_.unneeded(needed_digits); },
              .then = [] {},
              .changes = {}});
  return *found;
}

void SavedState::erase(const std::vector<std::string>& hashes,
                       const std::set<std::string>& needed_digits,
                       const std::function<void(const std::vector<SavedFiles::Unneeded>&)>& then) {
  const auto erased = std::make_shared<SavedFiles::Erased>();
  const auto error = std::make_shared<std::exception_ptr>();
  ask(kUnconfirmed,
      {.run = [this, hashes, needed_digits, erased,
               error] { *error = error_of([&] { files_.erase(hashes, needed_digits, *erased); }); },
       .then =
           [this, erased, then] {
             for (const auto& [name, record] : erased->names) {
               names_.insert_or_assign(name, record);
             }
             read_.clear();
             then(erased->trees);
           },
       .changes = {.name = {}, .erased = {hashes.begin(), hashes.end()}}});
  if (*error) {
    std::rethrow_exception(*error);
  }
}

std::optional<SavedFiles::Names::mapped_type> SavedState::known_as(const std::string& name) const {
  if (!unread_.empty()) {
    throw NotNow{unread_};
  }
  const auto known = names_.find(name);
  return known == names_.end() ? std::nullopt : std::optional{known->second};
}

void SavedState::ask(std::string_view slow, Job wanted) {
  const auto start = std::chrono::steady_clock::now();
  Lock lock{mutex_};
  if (job_ != nullptr || left_for_request_ <= Seconds::zero()) {
    throw NotNow{std::string{kSlow}};
  }
  const auto job = std::make_shared<Job>(std::move(wanted));
  job_ = job;
  changed_.notify_all();
  changed_.wait_for(lock, left_for_request_, [&job] { return job->done; });
  left_for_request_ -= std::chrono::steady_clock::now() - start;
  if (job->begun && !job->done) {
    throw NotNow{std::string{slow}};
  }
  job_.reset();
  if (!job->begun) {
    throw NotNow{std::string{kSlow}};
  }
  lock.unlock();
  if (job->error) {
    std::rethrow_exception(job->error);
  }
  job->then();
}

void SavedState::thread_main(const std::stop_token& ended) {
  const auto waits = [this] {
    return flying_.tried != flying_.changes || (job_ != nullptr && !job_->done) ||
           (!uncounted_start_.empty() && !start_failed_);
  };
  Lock lock{mutex_};
  while (true) {
    if (flying_.behind || start_failed_) {
      changed_.wait_for(lock, ended, kRetry, waits);
    } else if (!changed_.wait(lock, ended, waits)) {
      return;
    }
    const bool last = ended.stop_requested();
    thread_count_start(lock);
    thread_write_flying(lock);
    thread_do_job(lock);
    if (last) {
      return;
    }
  }
}

void SavedState::thread_count_start(Lock& lock) {
  if (uncounted_start_.empty()) {
    return;
  }
  const std::string start = uncounted_start_;
  lock.unlock();
  const bool failed = error_of([&] { write(starts_file_, start); }) != nullptr;
  lock.lock();
  start_failed_ = failed;
  if (!failed) {
    uncounted_start_.clear();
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

void SavedState::thread_do_job(Lock& lock) {
  const std::shared_ptr<Job> job = job_;
  if (job == nullptr || job->done) {
    return;
  }
  job->begun = true;
  lock.unlock();
  std::exception_ptr error = error_of(job->run);
  lock.lock();
  job->error = std::move(error);
  job->done = true;
  changed_.notify_all();
}

}  // namespace poseidon
