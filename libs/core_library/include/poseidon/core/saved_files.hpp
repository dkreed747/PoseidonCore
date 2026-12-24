#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace poseidon {

struct NotNow : std::runtime_error {
  using std::runtime_error::runtime_error;
};

std::string sha256(std::string_view text);
std::set<std::string> pins_in(std::string_view text);

struct NameRecord {
  enum class From : std::uint8_t { Client, File };
  struct Entry {
    std::string hash;
    bool subtree = false;
    bool operator==(const Entry&) const = default;
  };
  From from = From::Client;
  std::string over;
  std::vector<Entry> newest_first;
  bool operator==(const NameRecord&) const = default;
};

bool forget(NameRecord& record, const std::set<std::string>& hashes);

class SavedFiles {
 public:
  static constexpr std::uint64_t kBytesKeptFree = 64UL << 20U;
  static constexpr std::uint64_t kFilesKeptFree = 1000;
  static constexpr std::uint64_t kPartKeptFreeInFlight = 4;
  using Names = std::map<std::string, std::expected<NameRecord, std::string>>;

  explicit SavedFiles(const std::filesystem::path& state,
                      std::uint64_t bytes_kept_free = kBytesKeptFree);

  [[nodiscard]] const std::filesystem::path& old_library() const { return old_; }
  [[nodiscard]] bool has_old_library() const;
  [[nodiscard]] Names names() const;
  [[nodiscard]] std::optional<std::expected<NameRecord, std::string>> name(
      const std::string& name) const;
  void write_name(const std::string& name, const NameRecord& record);
  void remove_name(const std::string& name);

  [[nodiscard]] std::expected<std::string, std::string> revision(const std::string& hash) const;
  enum class For : std::uint8_t { Save, Flight };
  void write_revision(const std::string& hash, std::string_view text, For use = For::Save);

  struct Unneeded {
    std::string name;
    std::string hash;
    std::uint64_t bytes = 0;
  };
  [[nodiscard]] std::vector<Unneeded> unneeded(std::set<std::string> needed_digits) const;
  struct Erased {
    std::vector<Unneeded> trees;
    std::map<std::string, NameRecord> names;
  };
  void erase(const std::vector<std::string>& hashes, const std::set<std::string>& needed_digits,
             Erased& erased);

 private:
  [[nodiscard]] std::filesystem::path path_of(const std::string& hash) const;
  [[nodiscard]] std::optional<std::expected<std::string, std::string>> name_text(
      const std::string& name) const;
  void set_name(const std::string& name, const std::optional<std::string>& text);
  void refuse_if_full(std::size_t bytes, For use) const;

  std::filesystem::path old_;
  std::filesystem::path names_;
  std::filesystem::path revisions_;
  std::uint64_t bytes_kept_free_;
  std::set<std::string> synced_;
};

}  // namespace poseidon
