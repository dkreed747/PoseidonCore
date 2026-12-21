#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <stdexcept>
#include <utility>

#include "poseidon/core/library.hpp"

namespace poseidon {

struct FolderStore::File {
  std::filesystem::path path;
  Revision revision;
  std::uint64_t place = 0;
};

FolderStore::FolderStore(std::filesystem::path folder) : folder_{std::move(folder)} {
  std::filesystem::create_directories(folder_);
}

std::vector<FolderStore::File> FolderStore::files() const {
  static const std::regex kName{R"(([A-Za-z0-9_-]+)\.([0-9]{1,18})\.([0-9a-f]{16})\.yaml)"};
  std::vector<File> found;
  for (const auto& entry : std::filesystem::directory_iterator{folder_}) {
    const std::string name = entry.path().filename().string();
    if (std::smatch part; std::regex_match(name, part, kName)) {
      found.push_back({.path = entry.path(),
                       .revision = {.name = part[1], .hash = std::stoull(part[3], nullptr, 16)},
                       .place = std::stoull(part[2])});
    }
  }
  std::ranges::sort(found, std::ranges::greater{}, &File::place);
  return found;
}

void FolderStore::put(const Revision& revision, std::string_view text) {
  const std::vector<File> kept = files();
  const auto newest =
      std::ranges::find(kept, revision.name, [](const File& file) { return file.revision.name; });
  if (newest != kept.end() && newest->revision == revision) {
    return;
  }
  const std::filesystem::path path =
      folder_ / std::format("{}.{}.{:016x}.yaml", revision.name,
                            newest == kept.end() ? 1 : newest->place + 1, revision.hash);
  if (const auto old = std::ranges::find(kept, revision, &File::revision); old != kept.end()) {
    std::filesystem::rename(old->path, path);
    return;
  }
  // Written whole beside it, then renamed: a Core killed here leaves the file whole or not at all.
  const std::filesystem::path whole = folder_ / "saving.new";
  std::ofstream draft{whole};
  draft << text;
  draft.close();
  if (!draft.good()) {
    throw std::runtime_error("cannot write " + whole.string());
  }
  std::filesystem::rename(whole, path);
}

std::string FolderStore::get(std::uint64_t hash) const {
  for (const File& file : files()) {
    if (file.revision.hash == hash) {
      std::ifstream text{file.path};
      return {std::istreambuf_iterator<char>{text}, {}};
    }
  }
  throw std::runtime_error(std::format("{} has no {:016x}", folder_.string(), hash));
}

std::set<std::string> FolderStore::names() const {
  std::set<std::string> names;
  for (const File& file : files()) {
    names.insert(file.revision.name);
  }
  return names;
}

std::vector<std::uint64_t> FolderStore::history(const std::string& name) const {
  std::vector<std::uint64_t> hashes;
  for (const File& file : files()) {
    if (file.revision.name == name) {
      hashes.push_back(file.revision.hash);
    }
  }
  return hashes;
}

}  // namespace poseidon
