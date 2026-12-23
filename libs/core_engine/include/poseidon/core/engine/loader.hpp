#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "poseidon/registry.hpp"

namespace poseidon {

std::vector<std::string> load_plugins(const std::filesystem::path& directory, Registry& registry);

}  // namespace poseidon
