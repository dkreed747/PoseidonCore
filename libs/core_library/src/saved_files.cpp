#include "poseidon/core/saved_files.hpp"

#include <openssl/sha.h>
#include <sys/statvfs.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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

std::string tree_named_in(const std::filesystem::path& revision) {
  constexpr std::string_view kTree = "tree: ";
  std::ifstream file{revision};
  std::string line;
  while (std::getline(file, line) && line.starts_with("poseidon: ")) {
  }
  return line.starts_with(kTree) && is_name(line.substr(kTree.size())) ? line.substr(kTree.size())
                                                                       : "";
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

std::set<std::string> pins_in(std::string_view text) {
  constexpr std::size_t kDigits = 64;
  std::set<std::string> pins;
  for (std::size_t at = text.find('@'); at != std::string_view::npos; at = text.find('@', at)) {
    ++at;
    const std::size_t end = std::min(text.find_first_not_of("0123456789abcdef", at), text.size());
    if (end != at) {
      pins.emplace(text.substr(at, std::min(end - at, kDigits)));
    }
  }
  return pins;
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

void SavedFiles::refuse_if_full(std::size_t bytes, For use) const {
  const std::uint64_t part = use == For::Flight ? kPartKeptFreeInFlight : 1;
  struct statvfs disk{};
  if (::statvfs(revisions_.c_str(), &disk) != 0) {
    throw std::runtime_error("cannot tell how much room is left for " + revisions_.string());
  }
  const bool counts_files = disk.f_files != 0;
  if (disk.f_bavail * disk.f_frsize < (bytes_kept_free_ / part) + bytes ||
      (counts_files && disk.f_favail < kFilesKeptFree / part)) {
    throw NotNow{std::format(
        "the disk of the 'state' folder is nearly full. The last {} MiB and {} files are kept for "
        "the record of what flies. Make room on it first: `poseidon clean` lists what can go",
        (bytes_kept_free_ / part) >> 20U, kFilesKeptFree / part)};
  }
}

void SavedFiles::write_revision(const std::string& hash, std::string_view text, For use) {
  if (synced_.contains(hash) && revision(hash)) {
    return;
  }
  make_folder(revisions_);
  refuse_if_full(text.size(), use);
  replace(path_of(hash), text);
  sync(revisions_);
  synced_.insert(hash);
}

std::vector<SavedFiles::Unneeded> SavedFiles::unneeded(std::set<std::string> needed_digits) const {
  static const std::regex kRevision{"([0-9a-f]{64})\\.yaml"};
  std::map<std::string, std::uint64_t> left;
  if (std::filesystem::exists(revisions_)) {
    for (const auto& entry : std::filesystem::directory_iterator{revisions_}) {
      const std::string file = entry.path().filename().string();
      if (std::smatch part; std::regex_match(file, part, kRevision) && entry.is_regular_file()) {
        left.emplace(part[1], entry.file_size());
      }
    }
  }
  if (!left.empty() && !std::filesystem::exists(names_)) {
    throw NotNow{names_.string() + " is missing, so nobody knows which revisions are needed"};
  }
  for (const auto& [name, record] : names()) {
    if (!record) {
      throw NotNow{std::format(
          "{}, so nobody knows which revisions it needs. Delete '{}', and then save again the "
          "revision to keep: without a name, a clean-up takes them all",
          record.error(), name)};
    }
    const std::string newest = hex(record->newest_first.front().hash);
    if (!left.contains(newest)) {
      throw NotNow{
          std::format("the newest revision of '{}' is not in {}, so nobody knows which others it "
                      "needs. Save it "
                      "again or delete the name first",
                      name, revisions_.string())};
    }
    needed_digits.insert(newest);
  }
  while (!needed_digits.empty()) {
    const std::string digits = needed_digits.extract(needed_digits.begin()).value();
    auto found = left.lower_bound(digits);
    while (found != left.end() && found->first.starts_with(digits)) {
      const auto text = revision(from_hex(found->first));
      if (!text) {
        throw NotNow{text.error() + ", so nobody knows which revisions it needs. Save it again"};
      }
      needed_digits.merge(pins_in(*text));
      found = left.erase(found);
    }
  }
  std::vector<Unneeded> unneeded;
  unneeded.reserve(left.size());
  for (const auto& [digits, bytes] : left) {
    unneeded.push_back({.name = tree_named_in(revisions_ / (digits + ".yaml")),
                        .hash = from_hex(digits),
                        .bytes = bytes});
  }
  return unneeded;
}

bool forget(NameRecord& record, const std::set<std::string>& hashes) {
  return std::erase_if(record.newest_first, [&hashes](const NameRecord::Entry& entry) {
           return hashes.contains(entry.hash);
         }) > 0;
}

void SavedFiles::erase(const std::vector<std::string>& hashes,
                       const std::set<std::string>& needed_digits, Erased& erased) {
  const std::vector<Unneeded> all = unneeded(needed_digits);
  std::set<std::string> gone;
  for (const Unneeded& tree : all) {
    if (std::ranges::contains(hashes, tree.hash)) {
      gone.insert(tree.hash);
    }
  }
  for (auto& [name, record] : names()) {
    if (record && forget(*record, gone)) {
      write_name(name, *record);
      erased.names.insert_or_assign(name, *record);
    }
  }
  for (const Unneeded& tree : all) {
    if (gone.contains(tree.hash)) {
      std::filesystem::remove(path_of(tree.hash));
      synced_.erase(tree.hash);
      erased.trees.push_back(tree);
    }
  }
  if (!gone.empty()) {
    sync(revisions_);
  }
}

}  // namespace poseidon
