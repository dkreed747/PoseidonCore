#pragma once

#include <filesystem>
#include <string_view>

namespace poseidon {

// Files that must outlive a power cut. Both throw std::runtime_error if they cannot be done.

// Returns once the file, or the names in the folder, are on the disk.
void sync(const std::filesystem::path& path);
// Makes the file say this, whole or not at all. Its folder is still to be synced. One thread at a
// time may write in one folder.
void replace(const std::filesystem::path& path, std::string_view text);

}  // namespace poseidon
