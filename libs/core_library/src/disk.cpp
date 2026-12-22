#include "poseidon/core/disk.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace poseidon {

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

// Written whole beside it, then renamed: a Core killed here leaves the old file or the new.
void replace(const std::filesystem::path& path, std::string_view text) {
  const std::filesystem::path draft = path.parent_path() / "saving.new";
  if (!(std::ofstream{draft} << text).flush()) {
    throw std::runtime_error("cannot write " + draft.string());
  }
  sync(draft);
  std::filesystem::rename(draft, path);
}

}  // namespace poseidon
