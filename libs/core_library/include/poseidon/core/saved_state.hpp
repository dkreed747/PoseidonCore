#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/saved_files.hpp"
#include "poseidon/core/sighting.hpp"

namespace poseidon {

class SavedState {
 public:
  static constexpr int kMostRestarts = 3;
  static constexpr int kLeftIdle = kMostRestarts + 1;
  static constexpr double kSteadySeconds = 3600;
  static constexpr std::size_t kMostRead = 64;
  using Seconds = std::chrono::duration<double>;

  explicit SavedState(const std::filesystem::path& folder,
                      Seconds patience = std::chrono::seconds{1},
                      std::uint64_t bytes_kept_free = SavedFiles::kBytesKeptFree);
  SavedState(const SavedState&) = delete;
  SavedState& operator=(const SavedState&) = delete;
  SavedState(SavedState&&) = delete;
  SavedState& operator=(SavedState&&) = delete;
  ~SavedState() = default;

  [[nodiscard]] const Mission& interrupted() const { return interrupted_; }
  [[nodiscard]] std::expected<Progress, std::string> interrupted_progress() const;
  [[nodiscard]] std::expected<std::int64_t, std::string> interrupted_seconds_ago() const;
  void keep(Mission flying, double uptime, std::shared_ptr<const Progress> progress = nullptr);
  void drop_edits_of(const std::string& saved_hash);
  [[nodiscard]] std::uint64_t next_start() const;
  void count_start(std::uint64_t start);
  bool settle(Seconds patience);
  [[nodiscard]] bool behind();

  [[nodiscard]] const SavedFiles::Names& names() const { return names_; }
  [[nodiscard]] const std::string& unread() const { return unread_; }
  [[nodiscard]] const std::filesystem::path& old_library() const { return old_library_; }

  void begin_request();
  struct Changing {
    std::string name;
    std::set<std::string> erased;
  };
  [[nodiscard]] Changing changing();
  [[nodiscard]] std::expected<std::string, std::string> revision(const std::string& hash);
  void save(const std::string& name, const NameRecord& record,
            const std::map<std::string, std::string>& revisions, std::function<void()> then = {});
  void remove(const std::string& name, std::function<void()> then = {});
  [[nodiscard]] std::vector<SavedFiles::Unneeded> unneeded(
      const std::set<std::string>& needed_digits);
  void erase(const std::vector<std::string>& hashes, const std::set<std::string>& needed_digits,
             const std::function<void(const std::vector<SavedFiles::Unneeded>&)>& then);

 private:
  struct Job {
    std::function<void()> run;
    std::function<void()> then;
    Changing changes;
    std::exception_ptr error = nullptr;
    bool begun = false;
    bool done = false;
  };
  using Lock = std::unique_lock<std::mutex>;

  struct Text {
    std::string text;
    std::exception_ptr unsaved_edits = nullptr;
  };
  struct Kept {
    std::filesystem::path file;
    std::function<Text()> make;
    std::uint64_t changes = 0;
    std::uint64_t tried = 0;
    std::optional<std::chrono::steady_clock::time_point> waiting = std::nullopt;
    std::optional<std::string> written = std::nullopt;
    bool behind = false;
  };

  void read_interrupted();
  void read_names();
  void keep(Kept& kept, std::function<Text()> make);
  [[nodiscard]] bool late(const Kept& kept) const;
  void ask(std::string_view slow, Job wanted);
  [[nodiscard]] std::optional<SavedFiles::Names::mapped_type> known_as(
      const std::string& name) const;

  void thread_main(const std::stop_token& ended);
  void thread_write(Lock& lock, Kept& kept);
  void thread_do_job(Lock& lock);

  Seconds patience_;
  SavedFiles files_;
  SavedFiles::Names names_;
  std::string unread_;
  std::filesystem::path old_library_;
  std::map<std::string, std::string> read_;
  Seconds left_for_request_ = std::chrono::years{1};
  Mission interrupted_;
  std::expected<std::string, std::string> interrupted_progress_ =
      std::unexpected{"no mission was interrupted"};
  std::expected<Sighting, std::string> last_seen_ =
      std::unexpected{"the record does not say when it last flew"};
  std::set<std::string> without_edits_;
  Mission kept_mission_;
  Sighting seen_;
  double seen_at_ = -std::numeric_limits<double>::infinity();
  std::shared_ptr<const Progress> kept_progress_;

  std::mutex mutex_;
  std::condition_variable_any changed_;
  Kept flying_;
  Kept starts_;
  std::shared_ptr<Job> job_;
  std::jthread thread_;
};

}  // namespace poseidon
