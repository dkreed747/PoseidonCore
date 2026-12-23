#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "poseidon/core/disk.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/core/yaml.hpp"

namespace poseidon {
namespace {

// The last part of a file's name when no client gave the tree its name.
constexpr std::string_view kFile = "file";
constexpr std::string_view kNobody = "nobody";
constexpr std::string_view kUnsaved = "unsaved";
constexpr std::uint64_t kMaxPlace = 999'999'999'999'999'999;  // the 18 digits that `files` reads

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
  Namer namer = Namer::Client;
};

std::vector<FolderStore::File> FolderStore::files() const {
  static const std::regex kName{
      R"(([A-Za-z0-9_-]+)\.([0-9]{1,18})\.([0-9a-f]{64})(?:\.([0-9a-f]{64}|file|nobody|unsaved))?\.yaml)"};
  std::vector<File> found;
  for (const auto& entry : std::filesystem::directory_iterator{folder_}) {
    const std::string name = entry.path().filename().string();
    if (std::smatch part; std::regex_match(name, part, kName)) {
      const std::string last = part[4];
      Namer namer = Namer::Client;
      if (last == kFile) {
        namer = Namer::File;
      } else if (last == kNobody) {
        namer = Namer::Nobody;
      } else if (last == kUnsaved) {
        namer = Namer::Unsaved;
      }
      found.push_back({.path = entry.path(),
                       .revision = {.name = part[1], .hash = from_hex(part[3])},
                       .place = std::stoull(part[2]),
                       .over = namer == Namer::Client ? from_hex(last) : "",
                       .namer = namer});
    }
  }
  // Folders from before one count ran through all names have places that two names share.
  std::ranges::sort(found, {}, [](const File& file) { return std::pair{file.place, file.path}; });
  return found;
}

void FolderStore::put(const Kept& kept) {
  const auto& [revision, text, over, namer, shut] = kept;
  if (std::filesystem::create_directories(folder_)) {
    sync(std::filesystem::absolute(folder_).parent_path());
  }
  const std::vector<File> before = files();
  const std::uint64_t next = before.empty() ? 1 : before.back().place + 1;
  std::uint64_t place = next;
  for (const File& file : before) {
    if (file.revision.name == revision.name) {  // the last is the newest
      const bool same = file.revision == revision && file.over == over && file.namer == namer;
      place = same ? file.place : next;
    }
  }
  if (place > kMaxPlace) {
    throw std::runtime_error("no number is left after " + before.back().path.string() +
                             ": take that file away");
  }
  std::string last = over.empty() ? "" : "." + hex(over);
  if (namer == Namer::File) {
    last = std::format(".{}", kFile);
  } else if (namer == Namer::Nobody) {
    last = std::format(".{}", kNobody);
  } else if (namer == Namer::Unsaved) {
    last = std::format(".{}", kUnsaved);
  }
  // What was there is replaced and not trusted, so a save mends a damaged file.
  const std::filesystem::path path =
      folder_ / std::format("{}.{}.{}{}.yaml", revision.name, place, hex(revision.hash), last);
  const bool known = std::filesystem::exists(path);
  replace(path, text);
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

void FolderStore::remove(const std::function<bool(const Revision&)>& gone) {
  for (const File& file : files()) {
    if (gone(file.revision)) {
      std::filesystem::remove(file.path);
    }
  }
  sync(folder_);
}

std::vector<Store::Kept> FolderStore::read() const {
  std::vector<Kept> all;
  if (!std::filesystem::exists(folder_)) {
    return all;
  }
  for (const File& file : files()) {
    std::ostringstream text;
    std::error_code bad;  // then this one is left out, and not all
    bool shut = true;
    if (std::filesystem::is_regular_file(file.path, bad)) {  // to open a pipe would wait for ever
      const std::uintmax_t size = std::filesystem::file_size(file.path, bad);
      if (size <= kMaxText) {
        text << std::ifstream{file.path}.rdbuf();
      }
      shut = bad || (size <= kMaxText && text.view().size() < size);
    }
    all.push_back({.revision = file.revision,
                   .text = text.str(),
                   .over = file.over,
                   .namer = file.namer,
                   .shut = shut});
  }
  return all;
}

}  // namespace poseidon
