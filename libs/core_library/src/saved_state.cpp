#include "poseidon/core/saved_state.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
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
#include "poseidon/core/saved_progress.hpp"
#include "poseidon/core/sighting.hpp"

namespace poseidon {
namespace {
constexpr std::chrono::seconds kRetry{1};
constexpr std::string_view kNoFallback = "none";
constexpr std::string_view kFallback = "fallback";
constexpr std::string_view kEdited = "edited";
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
  if (text.empty()) {
    std::filesystem::remove(file);
  } else {
    replace(file, text);
  }
  sync(file.parent_path());
}

std::string first_line(const Mission& mission) {
  std::string line = std::format("{} {}", mission.restarts,
                                 Revision{.name = mission.name, .hash = mission.hash}.key());
  if (mission.edits != nullptr) {
    line += std::format(" {} {}", kEdited, hex(mission.edits->saved_hash));
  }
  if (mission.phase == Phase::Recovery) {
    line += std::format(" {}", kFallback);
  } else if (!mission.wants_fallback) {
    line += std::format(" {}", kNoFallback);
  }
  return line;
}

std::optional<Mission> mission_in(const std::string& first_line) {
  std::istringstream words{first_line};
  Mission mission{.phase = Phase::Mission, .name = ""};
  std::string key;
  words >> mission.restarts >> key;
  const auto flew = words ? revision_of(key) : std::nullopt;
  if (!flew || mission.restarts < 0 || mission.restarts > SavedState::kLeftIdle) {
    return std::nullopt;
  }
  mission.name = flew->name;
  mission.hash = flew->hash;
  for (std::string word; words >> word;) {
    if (word == kNoFallback) {
      mission.wants_fallback = false;
    } else if (word == kFallback) {
      mission.phase = Phase::Recovery;
    } else if (std::string saved; word == kEdited && words >> saved) {
      const auto revision = revision_of(flew->name + "@" + saved);
      if (!revision) {
        return std::nullopt;
      }
      mission.edits =
          std::make_shared<const Edits>(Edits{.saved_hash = revision->hash, .file = ""});
    } else {
      return std::nullopt;
    }
  }
  return mission;
}

std::string record(const Mission& mission, const Sighting& seen, const Progress* progress) {
  if (mission.name.empty()) {
    return "";
  }
  return std::format("{}\n{}\n{}", first_line(mission), seen.text(),
                     progress == nullptr ? "" : to_yaml(*progress));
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
    : patience_{patience}, files_{folder, bytes_kept_free} {
  if (folder.empty()) {
    return;
  }
  flying_.file = folder / "interrupted";
  starts_.file = folder / "starts";
  read_interrupted();
  read_names();
  thread_ = std::jthread{[this](const std::stop_token& ended) { thread_main(ended); }};
}

void SavedState::read_interrupted() {
  std::error_code unseen;
  if (!std::filesystem::exists(flying_.file, unseen)) {
    return;
  }
  std::ifstream left{flying_.file};
  std::string flew;
  std::getline(left, flew);
  std::string seen_line;
  std::getline(left, seen_line);
  if (const auto seen = Sighting::from_text(seen_line)) {
    last_seen_ = *seen;
  }
  if (const auto mission = mission_in(flew); !mission) {
    interrupted_ = {.phase = Phase::Mission, .name = "unknown"};
    interrupted_progress_ = std::unexpected{"the record is damaged"};
    last_seen_ = std::unexpected{"the record is damaged"};
  } else if (interrupted_ = *mission; interrupted_.hash.empty()) {
    interrupted_progress_ = std::unexpected{"its edits could not be saved"};
  } else {
    interrupted_progress_ = std::string{std::istreambuf_iterator<char>{left}, {}};
  }
  kept_mission_ = interrupted_;
}

std::expected<Progress, std::string> SavedState::interrupted_progress() const {
  return interrupted_progress_.and_then(progress_from_yaml);
}

std::expected<std::int64_t, std::string> SavedState::interrupted_seconds_ago() const {
  return last_seen_.and_then(
      [](const Sighting& seen) { return seen.seconds_until(Sighting::now()); });
}

void SavedState::drop_edits_of(const std::string& saved_hash) {
  const std::scoped_lock lock{mutex_};
  without_edits_.insert(saved_hash);
}

std::uint64_t SavedState::next_start() const {
  std::uint64_t last = 0;
  std::ifstream{starts_.file} >> last;
  return last + 1;
}

void SavedState::count_start(std::uint64_t start) {
  keep(starts_, [start] { return Text{.text = std::format("{}\n", start)}; });
}

void SavedState::keep(Mission flying, double uptime, std::shared_ptr<const Progress> progress) {
  if (uptime > kSteadySeconds && flying.restarts != kLeftIdle) {
    flying.restarts = 0;
  }
  const bool mission_flies = flying.phase == Phase::Mission && flying.restarts != kLeftIdle;
  {
    const std::scoped_lock lock{mutex_};
    if (!mission_flies && flying.edits && without_edits_.contains(flying.edits->saved_hash)) {
      flying.hash = flying.edits->saved_hash;
      flying.edits.reset();
    } else {
      without_edits_.clear();
    }
  }
  const bool flies = !flying.name.empty() && flying.restarts != kLeftIdle;
  const bool same_mission = flying == kept_mission_;
  const bool seen_long_ago = uptime - seen_at_ >= Sighting::kNotedEverySeconds;
  if (same_mission && progress == kept_progress_ && !(flies && seen_long_ago)) {
    return;
  }
  if (!same_mission || seen_long_ago) {
    seen_ = Sighting::now();
    seen_at_ = uptime;
  }
  kept_mission_ = flying;
  kept_progress_ = progress;
  keep(flying_, [this, mission = std::move(flying), seen = seen_, progress = std::move(progress)] {
    const std::exception_ptr unsaved = error_of([&] {
      if (mission.edits != nullptr && !mission.edits->file.empty()) {
        files_.write_revision(mission.hash, mission.edits->file, SavedFiles::For::Flight);
      }
    });
    if (unsaved == nullptr) {
      return Text{.text = record(mission, seen, progress.get())};
    }
    Mission without = mission;
    without.hash.clear();
    return Text{.text = record(without, seen, nullptr), .unsaved_edits = unsaved};
  });
}

void SavedState::keep(Kept& kept, std::function<Text()> make) {
  if (kept.file.empty()) {
    return;
  }
  {
    const std::scoped_lock lock{mutex_};
    kept.make = std::move(make);
    ++kept.changes;
    kept.waiting = kept.waiting.value_or(std::chrono::steady_clock::now());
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

bool SavedState::late(const Kept& kept) const {
  return kept.waiting && std::chrono::steady_clock::now() - *kept.waiting > patience_;
}

bool SavedState::behind() {
  const std::scoped_lock lock{mutex_};
  return flying_.behind || starts_.behind || late(flying_) || late(starts_);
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
    return flying_.tried != flying_.changes || starts_.tried != starts_.changes ||
           (job_ != nullptr && !job_->done);
  };
  Lock lock{mutex_};
  while (true) {
    if (flying_.behind || starts_.behind) {
      changed_.wait_for(lock, ended, kRetry, waits);
    } else if (!changed_.wait(lock, ended, waits)) {
      return;
    }
    const bool last = ended.stop_requested();
    thread_write(lock, flying_);
    thread_write(lock, starts_);
    thread_do_job(lock);
    if (last) {
      return;
    }
  }
}

void SavedState::thread_write(Lock& lock, Kept& kept) {
  if (!kept.behind && kept.tried == kept.changes) {
    return;
  }
  const std::function<Text()> make = kept.make;
  const std::uint64_t now = kept.changes;
  lock.unlock();
  const bool failed = error_of([&] {
                        Text next = make();
                        if (kept.written != next.text) {
                          kept.written.reset();
                          write(kept.file, next.text);
                          kept.written = std::move(next.text);
                        }
                        if (next.unsaved_edits) {
                          std::rethrow_exception(next.unsaved_edits);
                        }
                      }) != nullptr;
  lock.lock();
  const bool more = kept.changes != now;
  kept.behind = failed || (more && late(kept));
  kept.waiting = more ? std::optional{std::chrono::steady_clock::now()} : std::nullopt;
  kept.tried = now;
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
