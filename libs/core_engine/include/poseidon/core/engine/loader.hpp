#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "poseidon/registry.hpp"

namespace poseidon {

// Loads every `.so` in `directory` and below it, in path order, and lets each register into the
// registry. Returns one line per library it refused: not loadable, not a plugin, built for
// another Forge ABI, one that adds a composite, or a registration that threw (what it added before
// the refusal stays).
// Libraries are never unloaded, because the registry holds their code.
std::vector<std::string> load_plugins(const std::filesystem::path& directory, Registry& registry);

}  // namespace poseidon
