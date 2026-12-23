#include "poseidon/core/saved_files.hpp"

#include <openssl/sha.h>
#include <sys/statvfs.h>

#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "poseidon/core/disk.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/yaml.hpp"

namespace poseidon {
namespace {

constexpr std::string_view kMission = "mission";
constexpr std::string_view kSubtree = "subtree";

std::string text_of(const std::filesystem::path& path, std::uintmax_t most) {
  if (!std::filesystem::is_regular_file(path)) {
    throw std::runtime_error("is no file");
  }
  if (std::filesystem::file_size(path) > most) {
    throw std::runtime_error("is too large");
  }
  std::ostringstream text;
  std::ifstream file{path};
  if (!file || (file.peek() != std::ifstream::traits_type::eof() && !(text << file.rdbuf()))) {
    throw std::runtime_error("cannot be opened");
  }
  return std::move(text).str();
}

void make_folder(const std::filesystem::path& folder) {
  if (std::filesystem::create_directory(folder)) {
    sync(std::filesystem::absolute(folder).parent_path());
  }
}

std::string to_text(const NameRecord& record) {
  std::string text = record.from == NameRecord::From::File ? "from file\n" : "from client\n";
  if (!record.over.empty()) {
    text += std::format("over {}\n", hex(record.over));
  }
  for (const NameRecord::Entry& entry : record.newest_first) {
    text += std::format("{} {}\n", entry.subtree ? kSubtree : kMission, hex(entry.hash));
  }
  return text;
}

std::optional<NameRecord> name_record(const std::string& text) {
  static const std::regex kLine{"(over|mission|subtree) ([0-9a-f]{64})"};
  NameRecord record;
  std::istringstream lines{text};
  std::string line;
  if (!text.ends_with('\n') || !std::getline(lines, line) ||
      (line != "from file" && line != "from client")) {
    return std::nullopt;
  }
  record.from = line == "from file" ? NameRecord::From::File : NameRecord::From::Client;
  while (std::getline(lines, line)) {
    std::smatch part;
    if (!std::regex_match(line, part, kLine)) {
      return std::nullopt;
    }
    if (part[1] == "over") {
      record.over = from_hex(part[2]);
    } else {
      record.newest_first.push_back(
          {.hash = from_hex(part[2]), .subtree = part[1] == std::string{kSubtree}});
    }
  }
  return record.newest_first.empty() ? std::nullopt : std::optional{record};
}

}  // namespace

std::string sha256(std::string_view text) {
  std::string hash(SHA256_DIGEST_LENGTH, '\0');
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (SHA256(bytes, text.size(), reinterpret_cast<unsigned char*>(hash.data())) == nullptr) {
    throw std::runtime_error("OpenSSL has no SHA-256 here: check its configuration");
  }
  return hash;
}

SavedFiles::SavedFiles(const std::filesystem::path& state, std::uint64_t bytes_kept_free)
    : old_{state / "library"},
      names_{state / "names"},
      revisions_{state / "revisions"},
      bytes_kept_free_{bytes_kept_free} {}

bool SavedFiles::has_old_library() const {
  std::error_code unseen;
  return std::filesystem::exists(old_, unseen);
}

SavedFiles::Names SavedFiles::names() const {
  Names names;
  if (!std::filesystem::exists(names_)) {
    return names;
  }
  for (const auto& entry : std::filesystem::directory_iterator{names_}) {
    const std::string name = entry.path().filename().string();
    if (is_name(name)) {
      if (auto record = this->name(name)) {
        names.emplace(name, *std::move(record));
      }
    }
  }
  return names;
}

std::optional<std::expected<std::string, std::string>> SavedFiles::name_text(
    const std::string& name) const {
  const std::filesystem::path path = names_ / name;
  if (!std::filesystem::exists(std::filesystem::symlink_status(path))) {
    return std::nullopt;
  }
  try {
    return text_of(path, UINTMAX_MAX);
  } catch (const std::exception& error) {
    return std::unexpected{std::string{error.what()}};
  }
}

std::optional<std::expected<NameRecord, std::string>> SavedFiles::name(
    const std::string& name) const {
  const auto text = name_text(name);
  if (!text) {
    return std::nullopt;
  }
  if (*text) {
    if (auto record = name_record(**text)) {
      return *std::move(record);
    }
  }
  return std::unexpected{
      std::format("{} {}", (names_ / name).string(), *text ? "is damaged" : text->error())};
}

void SavedFiles::write_name(const std::string& name, const NameRecord& record) {
  make_folder(names_);
  set_name(name, to_text(record));
}

void SavedFiles::remove_name(const std::string& name) {
  if (std::filesystem::exists(std::filesystem::symlink_status(names_ / name))) {
    set_name(name, std::nullopt);
  }
}

void SavedFiles::set_name(const std::string& name, const std::optional<std::string>& text) {
  const std::filesystem::path path = names_ / name;
  const auto put = [&path](const std::optional<std::string>& said) {
    if (said) {
      replace(path, *said);
    } else {
      std::filesystem::remove(path);
    }
  };
  const auto known = name_text(name);
  put(text);
  try {
    sync(names_);
  } catch (const std::exception&) {
    put(known && *known ? std::optional{**known} : std::nullopt);
    throw;
  }
}

std::filesystem::path SavedFiles::path_of(const std::string& hash) const {
  return revisions_ / (hex(hash) + ".yaml");
}

std::expected<std::string, std::string> SavedFiles::revision(const std::string& hash) const {
  const std::filesystem::path path = path_of(hash);
  try {
    if (!std::filesystem::exists(std::filesystem::symlink_status(path))) {
      return std::unexpected{std::string{"it is not saved here"}};
    }
    std::string text = text_of(path, kMaxText);
    if (sha256(text) == hash) {
      return text;
    }
    return std::unexpected{path.string() + " was changed after the save"};
  } catch (const std::exception& error) {
    return std::unexpected{std::format("{} {}", path.string(), error.what())};
  }
}

void SavedFiles::refuse_if_full(std::size_t bytes) const {
  struct statvfs disk{};
  if (::statvfs(revisions_.c_str(), &disk) != 0) {
    throw std::runtime_error("cannot tell how much room is left for " + revisions_.string());
  }
  const bool counts_files = disk.f_files != 0;
  if (disk.f_bavail * disk.f_frsize < bytes_kept_free_ + bytes ||
      (counts_files && disk.f_favail < kFilesKeptFree)) {
    throw NotNow{std::format(
        "the disk of the 'state' folder is nearly full. The last {} MiB and {} files are kept for "
        "the record of what flies. Make room on it first: a delete frees none",
        bytes_kept_free_ >> 20U, kFilesKeptFree)};
  }
}

void SavedFiles::write_revision(const std::string& hash, std::string_view text) {
  if (synced_.contains(hash) && revision(hash)) {
    return;
  }
  make_folder(revisions_);
  refuse_if_full(text.size());
  replace(path_of(hash), text);
  sync(revisions_);
  synced_.insert(hash);
}

}  // namespace poseidon
