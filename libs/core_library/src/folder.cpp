#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "poseidon/core/library.hpp"

namespace poseidon {
namespace {

constexpr std::uintmax_t kMaxFile = 1U << 20U;  // bytes: from_yaml reads no more

// Returns once the file, or the names in the folder, are on the disk.
void sync(const std::filesystem::path& path) {
  const int opened = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);  // NOLINT(*-vararg)
  const bool synced = opened >= 0 && ::fsync(opened) == 0;
  if (opened >= 0) {
    ::close(opened);
  }
  if (!synced) {
    throw std::runtime_error("cannot write " + path.string());
  }
}

// The bytes that `hex` wrote.
std::string from_hex(const std::string& text) {
  std::string bytes;
  for (std::size_t at = 0; at < text.size(); at += 2) {
    bytes += static_cast<char>(std::stoi(text.substr(at, 2), nullptr, 16));
  }
  return bytes;
}

}  // namespace

struct FolderStore::File {
  std::filesystem::path path;
  Revision revision;
  std::uint64_t place = 0;
  std::string over;
};

std::vector<FolderStore::File> FolderStore::files() const {
  static const std::regex kName{
      R"(([A-Za-z0-9_-]+)\.([0-9]{1,18})\.([0-9a-f]{64})(?:\.([0-9a-f]{64}))?\.yaml)"};
  std::vector<File> found;
  for (const auto& entry : std::filesystem::directory_iterator{folder_}) {
    const std::string name = entry.path().filename().string();
    if (std::smatch part; std::regex_match(name, part, kName)) {
      found.push_back({.path = entry.path(),
                       .revision = {.name = part[1], .hash = from_hex(part[3])},
                       .place = std::stoull(part[2]),
                       .over = from_hex(part[4])});
    }
  }
  std::ranges::sort(found, {}, &File::place);
  return found;
}

void FolderStore::put(const Kept& kept) {
  const auto& [revision, text, over] = kept;
  if (std::filesystem::create_directories(folder_)) {
    sync(std::filesystem::absolute(folder_).parent_path());
  }
  const std::vector<File> before = files();
  std::uint64_t place = 1;
  for (const File& file : before) {
    if (file.revision.name == revision.name) {  // the last is the newest
      place = file.place + (file.revision == revision && file.over == over ? 0 : 1);
    }
  }
  // Written whole beside it, then renamed: a Core killed here leaves the file whole or not at all.
  // What was there is replaced and not trusted, so a save mends a damaged file.
  const std::filesystem::path draft = folder_ / "saving.new";
  const std::filesystem::path path =
      folder_ / std::format("{}.{}.{}{}.yaml", revision.name, place, hex(revision.hash),
                            over.empty() ? "" : "." + hex(over));
  if (!(std::ofstream{draft} << text).flush()) {
    throw std::runtime_error("cannot write " + draft.string());
  }
  sync(draft);
  const bool known = std::filesystem::exists(path);
  std::filesystem::rename(draft, path);
  std::error_code ignored;
  try {
    sync(folder_);
  } catch (const std::exception&) {  // what is refused must not be the newest at the next start
    if (!known) {
      std::filesystem::remove(path, ignored);
    }
    throw;
  }
  for (const File& file : before) {
    if (file.revision == revision && file.path != path) {
      std::filesystem::remove(file.path, ignored);  // one that stays is only the older place
    }
  }
}

std::vector<Store::Kept> FolderStore::read() const {
  std::vector<Kept> all;
  if (!std::filesystem::exists(folder_)) {
    return all;
  }
  for (const File& file : files()) {
    std::ostringstream text;
    if (std::filesystem::is_regular_file(file.path) &&  // to open a pipe would wait for ever
        std::filesystem::file_size(file.path) <= kMaxFile) {
      text << std::ifstream{file.path}.rdbuf();
    }
    all.push_back({.revision = file.revision, .text = text.str(), .over = file.over});
  }
  return all;
}

}  // namespace poseidon
