#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "poseidon/registry.hpp"

namespace poseidon {

// Loads every `.so` in `directory` and below it, in path order, and lets each register into the
// registry. Returns one line per library it refused: not loadable, not a plugin, built for
// another Forge ABI, or a registration that threw (what it added before the throw stays).
// Libraries are never unloaded, because the registry holds their code.
std::vector<std::string> load_plugins(const std::filesystem::path& directory, Registry& registry);

// What the loaded nodes need of the platform and the loaded Ios do not provide: one line per node
// port whose default is a world key no Io declares. Such a node still runs in a mission that binds
// the port to something else. A mission that leaves it unbound does not compile.
std::vector<std::string> unprovided(const Registry& registry);

}  // namespace poseidon
